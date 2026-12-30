// Pictures in notes and the reading view edited in place.
#include "window.h"

#include "clipboard.h"

#include "core/deferred_call.h"
#include "ui/builders.h"
#include "ui/controls/flex.h"
#include "ui/controls/image.h"
#include "ui/controls/input.h"
#include "ui/controls/label.h"
#include "ui/controls/scroll_view.h"

#include <glib.h>
#include <xkbcommon/xkbcommon.h>

#include <algorithm>
#include <format>

namespace carnet {
namespace {

std::vector<std::string> splitLines(std::string_view text) {
  std::vector<std::string> lines;
  for (std::size_t start = 0;;) {
    const auto end = text.find('\n', start);
    lines.emplace_back(text.substr(start, end == std::string_view::npos ? std::string_view::npos : end - start));
    if (end == std::string_view::npos) {
      return lines;
    }
    start = end + 1;
  }
}

std::string joinLines(const std::vector<std::string>& lines) {
  std::string out;
  for (std::size_t i = 0; i < lines.size(); ++i) {
    out += (i ? "\n" : "") + lines[i];
  }
  return out;
}

bool blank(std::string_view line) { return line.find_first_not_of(" \t\r") == std::string_view::npos; }

// Replaces the selection of `input` with `text` and leaves the caret after it.
void insertInto(Input& input, const std::string& text) {
  const auto start = std::min(input.anchorOffset(), input.cursorOffset());
  const auto end = std::max(input.anchorOffset(), input.cursorOffset());
  input.replaceRange(start, end, text);
  input.selectRange(start + text.size(), start + text.size());
}

} // namespace

void Window::addImage(Flex& parent, const md::Run& run) {
  const auto file = m_vault ? attach::resolve(*m_vault, tab().path, run.target) : std::nullopt;
  if (!file) {
    // Carnet works offline, so pictures on the web are not fetched: their address is a link.
    if (run.target.find("://") != std::string::npos) {
      addRuns(parent, {{md::Run::Kind::Url, run.markup.empty() ? md::escape(run.target) : run.markup, run.target}},
              m_readingSize, false, ColorRole::OnSurface);
      return;
    }
    parent.addChild(ui::label({.text = std::format("Missing picture: {}", attach::decode(run.target)),
                               .fontSize = m_readingSize, .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
                               .maxLines = 2}));
    return;
  }
  // In a row of its own, so the picture keeps its width instead of stretching across the page.
  Image* image = nullptr;
  auto row = ui::row({.align = FlexAlign::Start});
  row->addChild(ui::image({.out = &image, .fit = ImageFit::Contain, .styleRadius = Style::radiusMd,
                           .width = run.width > 0 ? static_cast<float>(run.width) : 1.0F, .height = 1.0F}));
  const int hint = static_cast<int>(run.width > 0 ? std::min<float>(static_cast<float>(run.width), m_readerColumn)
                                                  : m_readerColumn);
  image->setAsyncReadyCallback([this] { m_surface.requestLayout(); });
  image->setSourceFile(m_surface.renderTarget().renderer(), m_vault->absolute(*file).string(), {.targetSize = hint});
  m_readerImages.push_back({image, run.width, run.height});
  parent.addChild(std::move(row));
}

void Window::fitReader(float column) {
  m_readerColumn = column;
  bool changed = false;
  for (const auto& item : m_readerImages) {
    auto* image = item.image;
    const auto sourceWidth = static_cast<float>(image->sourceWidth());
    const auto sourceHeight = static_cast<float>(image->sourceHeight());
    const bool known = sourceWidth > 0.0F && sourceHeight > 0.0F;
    // Obsidian's sizes: "|300" sets the width and keeps the shape, "|300x200" sets both.
    float width = item.width > 0 ? static_cast<float>(item.width) : known ? sourceWidth : std::min(column, 320.0F);
    float height = item.height > 0 ? static_cast<float>(item.height)
                   : known         ? width * sourceHeight / sourceWidth
                                   : 1.0F; // until it is decoded
    if (image->loadState() == ImageLoadState::Failed) {
      width = 1.0F;
      height = 1.0F;
    }
    if (width > column) {
      height *= column / width;
      width = column;
    }
    if (std::abs(image->width() - width) > 0.5F || std::abs(image->height() - height) > 0.5F) {
      image->setSize(width, height);
      changed = true;
    }
  }
  if (m_inline && m_inline->input && m_inline->input->width() > 1.0F) {
    // The editor grows with its text, so the page scrolls instead of the block.
    auto* input = m_inline->input;
    const float height = std::max(input->documentHeight(), m_editorSize * 1.5F) + 2 * Style::spaceSm;
    if (std::abs(input->height() - height) > 0.5F) {
      input->setSize(input->width(), height);
      input->scrollToY(0.0F);
      changed = true;
    }
  }
  if (changed) {
    m_surface.requestLayout();
  }
}

void Window::editBlock(std::size_t index, std::optional<std::size_t> caret) {
  if (index >= m_readerBlocks.size() || m_inline || tab().path.empty() || specialTab(tab().path) || tableFormat()) {
    return;
  }
  const auto& block = m_readerBlocks[index];
  Node* node = block.node;
  auto* parent = dynamic_cast<Flex*>(node->parent());
  if (!parent) {
    return;
  }
  std::string source = block.source;
  while (!source.empty() && source.back() == '\n') {
    source.pop_back();
  }
  m_inline = InlineEdit{.path = tab().path, .first = block.first, .count = block.last - block.first,
                        .original = block.last - block.first};
  insertInlineEditor(*parent, node, source, caret);
}

void Window::editNewBlock() {
  if (m_inline || tab().path.empty() || specialTab(tab().path) || tableFormat()) {
    return;
  }
  const auto lines = splitLines(note(tab().path).text);
  // After the last line; a trailing newline leaves an empty last line, which the new text goes before.
  const auto first = lines.back().empty() ? lines.size() - 1 : lines.size();
  m_inline = InlineEdit{.path = tab().path, .first = first, .count = 0, .original = 0, .fresh = true};
  auto& content = *m_reader->content();
  // "This note is empty." goes while the first block is written.
  Node* placeholder = m_readerBlocks.empty() && !content.children().empty() ? content.children().back().get() : nullptr;
  insertInlineEditor(content, placeholder, {}, std::nullopt);
}

void Window::insertInlineEditor(Flex& parent, Node* replaced, const std::string& source, std::optional<std::size_t> caret) {
  auto input = std::make_unique<Input>();
  Input* field = input.get();
  field->setMultiline(true);
  field->setWrap(true);
  field->setLineEnding("\n");
  field->setFontSize(m_editorSize);
  if (!m_editorFont.empty()) {
    field->setFontFamily(m_editorFont);
  }
  field->setSurfaceRole(ColorRole::SurfaceContainerLow);
  field->setFrameRadius(Style::radiusMd);
  field->setHorizontalPadding(Style::spaceSm);
  field->setHighlight([this](std::string_view text, std::size_t from, std::size_t to) {
    return md::highlight(text, colors(), from, to);
  });
  field->setValue(source);
  field->setSize(1.0F, m_editorSize * 1.5F + 2 * Style::spaceSm);
  field->setOnChange([this](const std::string& text) { inlineChanged(text); });
  field->setOnKeyEvent([this](std::uint32_t sym, std::uint32_t modifiers) {
    if (sym == XKB_KEY_Escape && modifiers == 0) {
      DeferredCall::callLater([this] { finishInlineEdit(); });
      return true;
    }
    return false;
  });
  std::size_t at = parent.children().size();
  if (replaced) {
    for (std::size_t i = 0; i < parent.children().size(); ++i) {
      if (parent.children()[i].get() == replaced) {
        at = i + 1;
      }
    }
    replaced->setVisible(false);
    replaced->setParticipatesInLayout(false);
  }
  parent.insertChildAt(at, std::move(input));
  m_inline->input = field;
  m_selection.clear();
  m_input.setFocus(field->inputArea());
  const auto position = std::min(caret.value_or(source.size()), source.size());
  field->selectRange(position, position);
  updateFind(false); // the block's own text is not on the page while it is edited
  m_surface.requestLayout();
}

void Window::inlineChanged(const std::string& text) {
  if (!m_inline || m_inline->path != tab().path) {
    return;
  }
  auto& state = note(m_inline->path);
  auto lines = splitLines(state.text);
  if (m_inline->fresh) {
    if (text.empty()) {
      return; // nothing written yet: the note stays as it was
    }
    // A new paragraph needs a blank line after the one before it.
    if (m_inline->first > 0 && m_inline->first <= lines.size() && !blank(lines[m_inline->first - 1])) {
      lines.insert(lines.begin() + static_cast<std::ptrdiff_t>(m_inline->first), "");
      ++m_inline->first;
    }
    m_inline->fresh = false;
  }
  const auto first = std::min(m_inline->first, lines.size());
  const auto last = std::min(first + m_inline->count, lines.size());
  lines.erase(lines.begin() + static_cast<std::ptrdiff_t>(first), lines.begin() + static_cast<std::ptrdiff_t>(last));
  const auto replacement = splitLines(text);
  lines.insert(lines.begin() + static_cast<std::ptrdiff_t>(first), replacement.begin(), replacement.end());
  m_inline->count = replacement.size();
  state.text = joinLines(lines);
  state.dirty = true;
  m_saveTimer.start(std::chrono::milliseconds(700), [this] { saveNow(); });
  m_status->setText(statusText(state.text));
  m_surface.requestLayout();
}

std::ptrdiff_t Window::finishInlineEdit() {
  if (!m_inline) {
    return 0;
  }
  const auto delta = static_cast<std::ptrdiff_t>(m_inline->count) - static_cast<std::ptrdiff_t>(m_inline->original);
  const auto path = m_inline->path;
  if (m_input.focusedArea() == m_inline->input->inputArea()) {
    m_input.setFocus(nullptr);
  }
  m_inline.reset();
  saveNow();
  if (tab().path == path && tab().mode == Mode::Read) {
    rebuildReader();
    updateStatus();
  }
  return delta;
}

void Window::dropInlineEdit() {
  if (!m_inline) {
    return;
  }
  // Its text is already in the note; only the editor goes, so no key can reach a hidden field.
  if (m_inline->input) {
    if (m_input.focusedArea() == m_inline->input->inputArea()) {
      m_input.setFocus(nullptr);
    }
    m_inline->input->setEnabled(false);
  }
  m_inline.reset();
}

bool Window::pastePicture() {
  const bool editing = tab().mode == Mode::Edit && m_shownPath == tab().path && !m_shownPath.empty()
                       && m_input.focusedArea() == m_editor->inputArea();
  const bool inlineEditing = m_inline && m_input.focusedArea() == m_inline->input->inputArea();
  if (!m_clipboard || !m_clipboard->hasPicture() || tableFormat() || !(editing || inlineEditing || readerFocused())) {
    return false;
  }
  std::weak_ptr<int> lifetime = m_lifetime;
  m_clipboard->requestPicture([this, lifetime](std::optional<Picture> picture) {
    if (lifetime.expired()) {
      return;
    }
    const bool pictures = picture && (!picture->bytes.empty() || std::ranges::any_of(picture->files, [](const auto& file) {
      return attach::isImage(file);
    }));
    if (pictures) {
      insertPictures(*picture);
      return;
    }
    // Copied text that also came as a list of addresses (a link, a text file): paste it as text.
    m_clipboard->requestClipboardText([this, lifetime](std::optional<std::string> text) {
      if (lifetime.expired() || !text) {
        return;
      }
      if (m_inline && m_input.focusedArea() == m_inline->input->inputArea()) {
        insertInto(*m_inline->input, *text);
      } else if (tab().mode == Mode::Edit && m_shownPath == tab().path) {
        insertInto(*m_editor, *text);
      }
      m_surface.requestLayout();
    });
  });
  return true;
}

void Window::insertPictures(const Picture& picture, std::optional<std::size_t> afterBlock) {
  const auto path = tab().path;
  if (!m_vault || path.empty() || specialTab(path) || tableFormat()) {
    return;
  }
  const auto settings = attach::readSettings(*m_vault);
  std::string embeds;
  int skipped = 0;
  try {
    if (!picture.bytes.empty()) {
      const auto extension = attach::sniff(picture.bytes);
      if (extension.empty()) {
        showNotice("The clipboard holds no picture Carnet can show.", true);
        return;
      }
      const auto stored = attach::store(*m_vault, settings, path, attach::pastedName(extension), picture.bytes);
      embeds += attach::embed(*m_vault, settings, path, stored);
    }
    for (const auto& file : picture.files) {
      if (!attach::isImage(file)) {
        ++skipped;
        continue;
      }
      const auto stored = attach::bringIn(*m_vault, settings, path, file);
      embeds += (embeds.empty() ? "" : "\n") + attach::embed(*m_vault, settings, path, stored);
    }
  } catch (const std::exception& error) {
    showNotice(std::format("Could not add the picture: {}", error.what()), true);
  }
  m_fingerprint = m_vault->fingerprint(); // our own files are not an outside change
  refreshTree();
  if (skipped > 0) {
    showNotice(skipped == 1 ? "One file is not a picture and was left out."
                            : std::format("{} files are not pictures and were left out.", skipped));
  }
  if (!embeds.empty()) {
    insertEmbeds(embeds, afterBlock);
  }
}

void Window::insertEmbeds(const std::string& embeds, std::optional<std::size_t> afterBlock) {
  if (tab().mode == Mode::Edit && m_shownPath == tab().path) {
    m_input.setFocus(m_editor->inputArea());
    insertInto(*m_editor, embeds);
    m_surface.requestLayout();
    return;
  }
  if (m_inline && m_inline->input) {
    m_input.setFocus(m_inline->input->inputArea());
    insertInto(*m_inline->input, embeds);
    m_surface.requestLayout();
    return;
  }
  // The reading view: a paragraph of its own after the block, or at the end of the note.
  auto& state = note(tab().path);
  auto lines = splitLines(state.text);
  auto at = lines.back().empty() ? lines.size() - 1 : lines.size();
  if (afterBlock && *afterBlock < m_readerBlocks.size()) {
    at = std::min(m_readerBlocks[*afterBlock].last, lines.size());
  }
  std::vector<std::string> added;
  if (at > 0 && !blank(lines[at - 1])) {
    added.emplace_back();
  }
  for (auto& line : splitLines(embeds)) {
    added.push_back(std::move(line));
  }
  if (at < lines.size() && !blank(lines[at])) {
    added.emplace_back();
  }
  lines.insert(lines.begin() + static_cast<std::ptrdiff_t>(at), added.begin(), added.end());
  state.text = joinLines(lines);
  state.dirty = true;
  saveNow();
  rebuildReader();
  updateStatus();
}

void Window::chooseImage(std::optional<std::size_t> afterBlock) {
  if (tab().path.empty() || specialTab(tab().path) || tableFormat()) {
    return;
  }
  const auto unavailable = m_fileDialog.open(
      FileDialog::Kind::Pictures, "Insert Picture",
      [this, lifetime = std::weak_ptr<int>(m_lifetime), path = tab().path, afterBlock](std::vector<std::string> files) {
        // Only into the note it was asked for: the user may have moved on meanwhile.
        if (!lifetime.expired() && tab().path == path) {
          insertPictures(Picture{.bytes = {}, .files = std::move(files)}, afterBlock);
        }
      });
  if (unavailable) {
    showNotice(*unavailable, true);
  }
}

void Window::pictureDropped(Picture picture, float x, float y) {
  (void)x;
  if (tab().path.empty() || specialTab(tab().path) || tableFormat() || m_shade->visible()) {
    showNotice("Open a note to drop pictures into it.");
    return;
  }
  if (tab().mode == Mode::Edit || m_inline) {
    insertPictures(picture);
    return;
  }
  // In the reading view, after the block the picture was dropped on.
  std::optional<std::size_t> after;
  for (std::size_t i = 0; i < m_readerBlocks.size(); ++i) {
    float bx = 0.0F;
    float by = 0.0F;
    Node::absolutePosition(m_readerBlocks[i].node, bx, by);
    if (y >= by - 4.0F && y <= by + m_readerBlocks[i].node->height() + 4.0F) {
      after = i;
      break;
    }
  }
  insertPictures(picture, after);
}

} // namespace carnet
