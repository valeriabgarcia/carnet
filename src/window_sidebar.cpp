#include "window.h"

#include "core/deferred_call.h"
#include "manual_layout.h"
#include "ui/builders.h"
#include "ui/controls/context_menu.h"
#include "core/text_clipboard.h"
#include "ui/controls/input.h"

#include <gio/gio.h>

#include <algorithm>
#include <format>
#include <tuple>

namespace carnet {
namespace {

enum MenuId {
  OpenNewTab = 1,
  RenameItem,
  ToggleBookmark,
  TrashItem,
  NewNoteHere,
  NewFolderHere,
  CardColorNone = 20,
  CardColorPrimary,
  CardColorSecondary,
  CardColorTertiary,
  CardSizeReset = 30,
  OpenFolderVault = 50,
  ManageVaults,
  VaultBase = 100,
  FolderAll = 200,
  FolderBase = 201,
};

// "ToDo Lists" for "ToDo Lists/Shop.md"; "" at the top level.
std::string parentOf(const std::string& path) {
  const auto slash = path.rfind('/');
  return slash == std::string::npos ? std::string{} : path.substr(0, slash);
}

void clear(ScrollView& list) {
  auto& content = *list.content();
  while (!content.children().empty()) {
    content.removeChild(content.children().back().get());
  }
}

} // namespace

std::unique_ptr<Button> listRow(std::string text, const char* glyph, float indent, bool selected,
                                std::function<void()> click, std::function<void(float, float)> rightClick) {
  auto button = ui::button({.text = std::move(text), .glyph = glyph ? std::optional<std::string>(glyph) : std::nullopt, .fontSize = Style::fontSizeBody,
                            .glyphSize = Style::baseGlyphSize - 2.0F, .controlHeight = 28.0F,
                            .variant = ButtonVariant::Ghost, .paddingRight = Style::spaceSm,
                            .paddingLeft = Style::spaceSm + indent, .styleRadius = Style::radiusMd,
                            .onClick = std::move(click)});
  button->setContentAlign(ButtonContentAlign::Start);
  styleRow(*button, selected);
  if (rightClick) {
    // The menu opens where the pointer is, next to the row it belongs to.
    button->setOnRightClickWithPointer([rightClick](float x, float y, std::uint32_t, std::uint32_t) { rightClick(x, y); });
  }
  return button;
}

void Window::buildSidebar() {
  auto sidebar = std::make_unique<ManualBox>();
  m_sidebar = sidebar.get();
  sidebar->setFill(clearColorSpec());
  sidebar->setClipChildren(true); // it slides open and closed


  for (ScrollView** list : {&m_tree, &m_searchResults, &m_bookmarkList}) {
    auto view = std::make_unique<ScrollView>();
    *list = view.get();
    view->setFill(clearColorSpec());
    view->setRadius(0);
    view->setViewportPaddingH(Style::spaceSm);
    view->setViewportPaddingV(Style::spaceXs);
    view->content()->setAlign(FlexAlign::Stretch);
    view->content()->setGap(1.0F);
    sidebar->addChild(std::move(view));
  }
  sidebar->addChild(ui::input({.out = &m_searchInput, .placeholder = "Search notes…", .fontSize = Style::fontSizeBody,
                               .controlHeight = Style::controlHeightSm, .clearButtonEnabled = true}));
  m_searchInput->setOnChange([this](const std::string&) {
    m_searchTimer.start(std::chrono::milliseconds(200), [this] { refreshSearch(); });
  });

  // The vault switcher sits at the bottom left, as in Obsidian.
  sidebar->addChild(ui::button({.out = &m_vaultButton, .text = "", .glyph = "selector",
                                .fontSize = Style::fontSizeBody, .glyphSize = Style::baseGlyphSize,
                                .controlHeight = Style::controlHeightSm, .variant = ButtonVariant::Ghost,
                                .tooltip = "Switch vault", .onClick = [this] {
                                  float x = 0.0F;
                                  float y = 0.0F;
                                  Node::absolutePosition(m_vaultButton, x, y);
                                  openMenu(Menu::Vault, {}, x, y);
                                }}));
  m_vaultButton->setContentAlign(ButtonContentAlign::Start);
  sidebar->addChild(ui::button({.out = &m_helpButton, .glyph = "help", .glyphSize = Style::baseGlyphSize,
                                .controlHeight = Style::controlHeightSm, .variant = ButtonVariant::Ghost,
                                .tooltip = "Keyboard shortcuts (F1)", .minWidth = Style::controlHeightSm,
                                .onClick = [this] { openDialog(Dialog::Shortcuts); }}));
  m_root->addChild(std::move(sidebar));
  m_root->addChild(ui::box({.out = &m_divider, .fill = clearColorSpec(), .visible = false})); // no line by the ribbon
  // What is being dragged, and where it would go, beside the pointer.
  auto ghost = ui::row({.out = &m_dragGhost, .align = FlexAlign::Center, .gap = Style::spaceXs,
                        .padding = Style::spaceSm, .fill = colorSpecFromRole(ColorRole::SurfaceContainerHigh),
                        .styleRadius = Style::radiusMd});
  m_dragGhost->setBorder(colorSpecFromRole(ColorRole::Primary, 0.5F), 1.0F);
  ghost->addChild(ui::glyph({.glyph = "arrow-right", .glyphSize = Style::baseGlyphSize - 2.0F,
                             .color = colorSpecFromRole(ColorRole::Primary)}));
  ghost->addChild(ui::label({.out = &m_dragLabel, .text = "", .fontSize = Style::fontSizeBody,
                             .color = colorSpecFromRole(ColorRole::OnSurface), .maxLines = 1}));
  ghost->setHitTestVisible(false);
  ghost->setVisible(false);
  ghost->setZIndex(9);
  m_root->addChild(std::move(ghost));
  setPanel(m_panel);
}

void Window::setPanel(Panel panel) {
  m_panel = panel;
  m_tree->setVisible(panel == Panel::Files);
  m_searchInput->setVisible(panel == Panel::Search);
  m_searchResults->setVisible(panel == Panel::Search);
  m_bookmarkList->setVisible(panel == Panel::Bookmarks);
  if (panel == Panel::Search) {
    m_input.setFocus(m_searchInput->inputArea());
    m_searchInput->selectAll();
  }
  if (panel == Panel::Bookmarks && m_vault) {
    refreshBookmarks();
  }
  saveSettings();
  m_surface.requestLayout();
}

void Window::refreshTree() {
  if (!m_vault || m_dragging) {
    return;
  }
  clear(*m_tree);
  m_treeRows.clear();
  const auto current = m_tabs.empty() ? std::string{} : tab().path;
  std::string hiddenUnder; // a collapsed folder: skip everything inside it
  for (const auto& entry : m_vault->entries()) {
    if (!hiddenUnder.empty() && entry.path.starts_with(hiddenUnder)) {
      continue;
    }
    hiddenUnder.clear();
    // A small even step per level; files start where their sibling folders' chevrons do.
    const float indent = static_cast<float>(entry.depth) * 12.0F;
    const auto path = entry.path;
    const auto menu = [this, path](float x, float y) {
      DeferredCall::callLater([this, path, x, y] { openMenu(Menu::Tree, path, x, y); });
    };
    if (entry.folder) {
      const bool collapsed = m_collapsed.contains(path);
      if (collapsed) {
        hiddenUnder = path + "/";
      }
      auto folderRow = listRow(entry.name, collapsed ? "chevron-right" : "chevron-down", indent, false,
                               [this, path] {
                                 if (std::exchange(m_dragSuppress, false)) {
                                   return;
                                 }
                                 if (!m_collapsed.erase(path)) {
                                   m_collapsed.insert(path);
                                 }
                                 saveSettings();
                                 DeferredCall::callLater([this] { refreshTree(); });
                               },
                               menu);
      // A folder icon between the chevron and the name, open while expanded.
      auto icon = ui::glyph({.glyph = collapsed ? "folder" : "folder-open", .glyphSize = Style::baseGlyphSize - 1.0F,
                             .color = colorSpecFromRole(ColorRole::OnSurfaceVariant)});
      icon->setHitTestVisible(false);
      const auto& children = folderRow->children();
      std::size_t at = children.size();
      for (std::size_t i = 0; i < children.size(); ++i) {
        if (children[i].get() == folderRow->label()) {
          at = i;
          break;
        }
      }
      folderRow->insertChildAt(at, std::move(icon));
      wireDrag(*folderRow, path);
      m_treeRows.push_back({folderRow.get(), path, path, true});
      m_tree->content()->addChild(std::move(folderRow));
      continue;
    }
    auto button = listRow(entry.name, nullptr, indent, path == current,
                      [this, path, kind = entry.kind] {
                        if (std::exchange(m_dragSuppress, false)) {
                          return;
                        }
                        if (kind.empty() || table::formatFor(path)) {
                          // Notes, and TSV and CSV tables, open in Carnet.
                          DeferredCall::callLater([this, path] { open(path); });
                        } else if (kind == "canvas" || kind == "base") {
                          showNotice(std::format("{} files open in a later version of Carnet.",
                                                 kind == "canvas" ? "Canvas" : "Base"));
                        } else {
                          // Images, PDFs, ...: the desktop's default app.
                          const auto uri = g_filename_to_uri(m_vault->absolute(path).string().c_str(), nullptr, nullptr);
                          g_app_info_launch_default_for_uri(uri, nullptr, nullptr);
                          g_free(uri);
                        }
                      },
                      menu);
    if (!entry.kind.empty()) {
      auto upper = entry.kind;
      std::ranges::transform(upper, upper.begin(), [](unsigned char c) { return std::toupper(c); });
      button->setBadge(upper);
    }
    wireDrag(*button, path);
    m_treeRows.push_back({button.get(), path, parentOf(path), false});
    m_tree->content()->addChild(std::move(button));
  }
  // Right-clicking empty space offers new notes and folders at the top level.
  m_tree->content()->addChild(ui::inputArea({.acceptedButtons = InputArea::buttonMask(BTN_RIGHT), .height = 120.0F,
                                             .onPress = [this](const InputArea::PointerData& event) {
                                               if (event.pressed) {
                                                 openMenu(Menu::Tree, {}, m_pointerX, m_pointerY);
                                               }
                                             }}));
  m_surface.requestLayout();
}

void Window::refreshSearch() {
  clear(*m_searchResults);
  if (!m_vault) {
    return;
  }
  const auto query = m_searchInput->value();
  if (query.empty()) {
    m_searchResults->content()->addChild(ui::label({.text = "Type to search note names and text.",
                                                    .fontSize = Style::fontSizeCaption,
                                                    .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
                                                    .maxLines = 3}));
    m_surface.requestLayout();
    return;
  }
  const auto hits = m_vault->search(query);
  std::string lastPath;
  for (const auto& hit : hits) {
    const auto path = hit.path;
    if (path != lastPath) {
      lastPath = path;
      auto title = listRow(noteName(path), "file-text", 0.0F, false,
                       [this, path] { DeferredCall::callLater([this, path] { open(path); }); });
      title->setFontSize(Style::fontSizeBody);
      m_searchResults->content()->addChild(std::move(title));
    }
    if (hit.line > 0) {
      auto line = listRow(hit.text, nullptr, 22.0F, false,
                      [this, path] { DeferredCall::callLater([this, path] { open(path); }); });
      line->setFontSize(Style::fontSizeCaption);
      m_searchResults->content()->addChild(std::move(line));
    }
  }
  if (hits.empty()) {
    m_searchResults->content()->addChild(ui::label({.text = "No matches.", .fontSize = Style::fontSizeCaption,
                                                    .color = colorSpecFromRole(ColorRole::OnSurfaceVariant)}));
  }
  m_surface.requestLayout();
}

void Window::refreshBookmarks() {
  clear(*m_bookmarkList);
  if (!m_vault) {
    return;
  }
  const auto bookmarks = m_vault->bookmarks();
  for (const auto& bookmark : bookmarks) {
    if (bookmark.type == "file" && m_vault->exists(bookmark.path)) {
      const auto path = bookmark.path;
      m_bookmarkList->content()->addChild(
          listRow(bookmark.title.empty() ? noteName(path) : bookmark.title, "bookmark", 0.0F,
              !m_tabs.empty() && tab().path == path,
              [this, path] { DeferredCall::callLater([this, path] { open(path); }); }));
    } else if (bookmark.type == "search") {
      const auto query = bookmark.query;
      m_bookmarkList->content()->addChild(listRow(bookmark.title.empty() ? query : bookmark.title, "search", 0.0F, false,
                                              [this, query] {
                                                m_searchInput->setValue(query);
                                                setPanel(Panel::Search);
                                                refreshSearch();
                                              }));
    }
  }
  if (m_bookmarkList->content()->children().empty()) {
    m_bookmarkList->content()->addChild(ui::label({.text = "No bookmarks yet. Use ⋮ › Bookmark on a note.",
                                                   .fontSize = Style::fontSizeCaption,
                                                   .color = colorSpecFromRole(ColorRole::OnSurfaceVariant),
                                                   .maxLines = 3}));
  }
  m_surface.requestLayout();
}

void Window::openMenu(Menu menu, std::string path, float x, float y) {
  std::vector<ContextMenuControlEntry> entries;
  const bool folder = !path.empty() && std::ranges::any_of(m_vault->entries(), [&path](const Entry& entry) {
    return entry.folder && entry.path == path;
  });
  switch (menu) {
  case Menu::Note:
    if (path.empty()) {
      return;
    }
    entries = {
        {.id = ToggleBookmark, .label = m_vault->bookmarked(path) ? "Remove bookmark" : "Bookmark",
         .glyph = "bookmark"},
        {.id = RenameItem, .label = "Rename…", .glyph = "pencil"},
        {.label = "", .separator = true},
        {.id = TrashItem, .label = "Move to trash", .glyph = "trash"},
    };
    break;
  case Menu::Tree:
    if (path.empty() || folder) {
      entries.push_back({.id = NewNoteHere, .label = "New note", .glyph = "file-plus"});
      entries.push_back({.id = NewFolderHere, .label = "New folder", .glyph = "folder-plus"});
    } else {
      entries.push_back({.id = OpenNewTab, .label = "Open in new tab", .glyph = "plus"});
      entries.push_back({.id = ToggleBookmark, .label = m_vault->bookmarked(path) ? "Remove bookmark" : "Bookmark",
                         .glyph = "bookmark"});
      if (tab().path == cardsTab) {
        // In Cards View a card can take one of the palette's three accent colours.
        const auto colored = m_cardColors.find(path);
        const auto chosen = colored != m_cardColors.end() ? std::optional{colored->second} : std::nullopt;
        entries.push_back({.label = "", .separator = true});
        entries.push_back({.label = "Card color", .header = true});
        entries.push_back({.id = CardColorNone, .label = "None", .radio = true, .toggleState = chosen ? 0 : 1,
                           .indicatorColor = colorSpecFromRole(ColorRole::SurfaceContainerHighest)});
        for (const auto& [id, role, name] : {std::tuple{CardColorPrimary, ColorRole::Primary, "Primary"},
                                             std::tuple{CardColorSecondary, ColorRole::Secondary, "Secondary"},
                                             std::tuple{CardColorTertiary, ColorRole::Tertiary, "Tertiary"}}) {
          entries.push_back({.id = id, .label = name, .radio = true, .toggleState = chosen == role ? 1 : 0,
                             .indicatorColor = colorSpecFromRole(role)});
        }
        // The size comes from dragging the card's corner; this puts it back.
        if (m_cardLayouts.contains(path)) {
          entries.push_back({.label = "", .separator = true});
          entries.push_back({.id = CardSizeReset, .label = "Reset card size", .glyph = "arrows-diagonal-minimize"});
        }
      }
    }
    if (!path.empty()) {
      entries.push_back({.id = RenameItem, .label = "Rename…", .glyph = "pencil"});
      entries.push_back({.label = "", .separator = true});
      entries.push_back({.id = TrashItem, .label = "Move to trash", .glyph = "trash"});
    }
    break;
  case Menu::Vault: {
    const std::vector<std::string> vaults = m_knownVaults;
    for (std::size_t i = 0; i < vaults.size() && i < 20; ++i) {
      // Where it lives, beside the name: two vaults may both be called "Notes".
      entries.push_back({.id = VaultBase + static_cast<int>(i), .label = vaultName(vaults[i]), .radio = true,
                         .toggleState = vaults[i] == m_vault->root().string() ? 1 : 0, .glyph = "folder",
                         .shortcut = tildePath(std::filesystem::path(vaults[i]).parent_path())});
    }
    entries.push_back({.label = "", .separator = true});
    entries.push_back({.id = OpenFolderVault, .label = "Open folder as vault…", .glyph = "folder-open"});
    entries.push_back({.id = ManageVaults, .label = "Manage vaults…", .glyph = "settings"});
    m_menu->setOnActivate([this, vaults](const ContextMenuControlEntry& entry) {
      const int id = entry.id;
      closeMenu();
      if (id == OpenFolderVault) {
        chooseVault();
      } else if (id == ManageVaults) {
        DeferredCall::callLater([this] { openDialog(Dialog::Vaults); });
      } else if (id >= VaultBase && static_cast<std::size_t>(id - VaultBase) < vaults.size()) {
        const auto chosen = vaults[static_cast<std::size_t>(id - VaultBase)];
        DeferredCall::callLater([this, chosen] { openVault(chosen); });
      }
    });
    break;
  }
  case Menu::Tabs: {
    entries.push_back({.id = 1, .label = std::format("Bookmark {} tab{}", m_tabs.size(), m_tabs.size() == 1 ? "" : "s"),
                       .glyph = "bookmark"});
    entries.push_back({.id = 2, .label = "Close all tabs", .glyph = "x"});
    entries.push_back({.label = "", .separator = true});
    for (std::size_t i = 0; i < m_tabs.size() && i < 30; ++i) {
      const auto& item = m_tabs[i].path;
      entries.push_back({.id = 100 + static_cast<int>(i),
                         .label = item.empty()        ? std::string("New tab")
                                  : item == graphTab ? std::string("Graph view")
                                  : item == cardsTab ? std::string("Cards View")
                                                     : noteName(item),
                         .radio = true, .toggleState = i == m_selected ? 1 : 0,
                         .glyph = item.empty() ? "plus" : item == graphTab ? "affiliate" : item == cardsTab ? "layout-grid"
                                                                                                         : "file-text"});
    }
    m_menu->setOnActivate([this](const ContextMenuControlEntry& entry) {
      const int id = entry.id;
      closeMenu();
      DeferredCall::callLater([this, id] {
        if (id == 1) {
          for (const auto& item : m_tabs) {
            if (!item.path.empty() && !specialTab(item.path) && !m_vault->bookmarked(item.path)) {
              m_vault->setBookmarked(item.path, true);
            }
          }
          refreshBookmarks();
          showNotice("Open tabs bookmarked.");
        } else if (id == 2) {
          saveNow();
          m_tabs.assign(1, Tab{});
          m_selected = 0;
          m_shownPath.clear();
          rebuildTabs();
          showCurrent();
          saveSettings();
        } else if (id >= 100) {
          selectTab(static_cast<std::size_t>(id - 100));
        }
      });
    });
    break;
  }
  case Menu::Folders: {
    // Every folder, or the whole vault; `path` says which view asks.
    const bool graph = path == "graph";
    const auto& chosen = graph ? m_graphFolder : m_cardsFolder;
    std::vector<std::string> folders;
    for (const auto& entry : m_vault->entries()) {
      if (entry.folder && folders.size() < 60) {
        folders.push_back(entry.path);
      }
    }
    entries.push_back({.id = FolderAll, .label = "All folders", .radio = true, .toggleState = chosen.empty() ? 1 : 0,
                       .glyph = "folder-open"});
    if (!folders.empty()) {
      entries.push_back({.label = "", .separator = true});
    }
    for (std::size_t i = 0; i < folders.size(); ++i) {
      entries.push_back({.id = FolderBase + static_cast<int>(i), .label = vaultName(folders[i]), .radio = true,
                         .toggleState = folders[i] == chosen ? 1 : 0, .glyph = "folder",
                         .shortcut = parentOf(folders[i])});
    }
    m_menu->setOnActivate([this, graph, folders](const ContextMenuControlEntry& entry) {
      const int id = entry.id;
      closeMenu();
      std::string folder;
      if (id >= FolderBase && static_cast<std::size_t>(id - FolderBase) < folders.size()) {
        folder = folders[static_cast<std::size_t>(id - FolderBase)];
      } else if (id != FolderAll) {
        return;
      }
      DeferredCall::callLater([this, graph, folder] { setViewFolder(graph, folder); });
    });
    break;
  }
  case Menu::Reader: {
    // Copying from the reading view: the selection, the block under the pointer, or the whole note.
    const bool block = m_readerMenuBlock >= 0 && static_cast<std::size_t>(m_readerMenuBlock) < m_readerBlocks.size();
    entries.push_back({.id = 1, .label = "Copy", .enabled = !m_selection.empty(), .glyph = "copy", .shortcut = "Ctrl+C"});
    entries.push_back({.id = 4, .label = "Select all", .glyph = "select-all", .shortcut = "Ctrl+A"});
    entries.push_back({.label = "", .separator = true});
    entries.push_back({.id = 2, .label = "Copy as Markdown", .enabled = block, .glyph = "markdown"});
    entries.push_back({.label = "", .separator = true});
    entries.push_back({.id = 3, .label = "Copy whole note", .glyph = "file-text"});
    entries.push_back({.label = "", .separator = true});
    entries.push_back({.id = 5, .label = "Edit block", .enabled = block, .glyph = "pencil"});
    entries.push_back({.id = 6, .label = "Insert picture…", .glyph = "photo"});
    m_menu->setOnActivate([this](const ContextMenuControlEntry& entry) {
      const int id = entry.id;
      closeMenu();
      if (id == 5 || id == 6) {
        const auto index = m_readerMenuBlock >= 0 ? std::optional(static_cast<std::size_t>(m_readerMenuBlock)) : std::nullopt;
        DeferredCall::callLater([this, id, index] {
          if (id == 6) {
            chooseImage(index);
          } else if (index && !m_inline) {
            editBlock(*index);
          }
        });
        return;
      }
      if (id == 1) {
        copySelection();
        return;
      }
      if (id == 4) {
        m_selection.selectAll(m_surface.renderTarget().renderer());
        m_surface.requestLayout();
        return;
      }
      auto* clipboard = Input::textClipboard();
      if (!clipboard) {
        return;
      }
      std::string text;
      if (id == 3) {
        text = note(tab().path).text;
      } else if (m_readerMenuBlock >= 0 && static_cast<std::size_t>(m_readerMenuBlock) < m_readerBlocks.size()) {
        text = m_readerBlocks[static_cast<std::size_t>(m_readerMenuBlock)].source;
      }
      while (!text.empty() && text.back() == '\n') {
        text.pop_back();
      }
      if (!text.empty()) {
        clipboard->setClipboardText(std::move(text));
        showNotice("Copied.");
      }
    });
    break;
  }
  case Menu::None:
  case Menu::Editor: return;
  }
  if (menu != Menu::Vault && menu != Menu::Tabs && menu != Menu::Folders && menu != Menu::Reader) {
    m_menu->setOnActivate([this, path](const ContextMenuControlEntry& entry) {
      const int id = entry.id;
      closeMenu();
      DeferredCall::callLater([this, id, path] {
        switch (id) {
        case OpenNewTab: open(path, true); break;
        case RenameItem: openDialog(Dialog::Rename, path); break;
        case ToggleBookmark:
          try {
            m_vault->setBookmarked(path, !m_vault->bookmarked(path));
          } catch (const std::exception& error) {
            showNotice(error.what(), true);
          }
          refreshBookmarks();
          break;
        case TrashItem: openDialog(Dialog::Delete, path); break;
        case NewNoteHere: newNote(path); break;
        case NewFolderHere: openDialog(Dialog::NewFolder, path); break;
        case CardColorNone:
        case CardColorPrimary:
        case CardColorSecondary:
        case CardColorTertiary:
          if (id == CardColorNone) {
            m_cardColors.erase(path);
          } else {
            m_cardColors[path] = id == CardColorPrimary     ? ColorRole::Primary
                                 : id == CardColorSecondary ? ColorRole::Secondary
                                                            : ColorRole::Tertiary;
          }
          saveSettings();
          rebuildCards();
          break;
        case CardSizeReset:
          m_cardLayouts.erase(path);
          saveSettings();
          rebuildCards();
          break;
        default: break;
        }
      });
    });
  }
  m_menu->setOnSubmenuOpen({});
  m_menu->setEntries(std::move(entries));
  m_menu->setHighlightedIndex(0);
  m_menuKind = menu;
  m_menuPath = std::move(path);
  m_menuX = x;
  m_menuY = y;
  m_menuDismiss->setVisible(true);
  m_menuFrame->setVisible(true);
  fadeIn(*m_menuFrame);
  m_surface.requestLayout();
}

void Window::setViewFolder(bool graph, std::string folder) {
  (graph ? m_graphFolder : m_cardsFolder) = std::move(folder);
  checkViewFolders();
  saveSettings();
  if (graph) {
    m_graphPanX = 0.0F;
    m_graphPanY = 0.0F;
    if (!m_tabs.empty() && tab().path == graphTab) {
      rebuildGraph();
    }
  } else {
    rebuildCards();
  }
}

void Window::checkViewFolders() {
  // A filter on a folder that is gone shows the whole vault again.
  for (auto* folder : {&m_cardsFolder, &m_graphFolder}) {
    if (!folder->empty() && m_vault
        && !std::ranges::any_of(m_vault->entries(), [folder](const Entry& entry) {
             return entry.folder && entry.path == *folder;
           })) {
      folder->clear();
    }
  }
  if (m_cardsFolderButton) {
    m_cardsFolderButton->setText(m_cardsFolder.empty() ? "All folders" : vaultName(m_cardsFolder));
  }
  if (m_graphFolderButton) {
    m_graphFolderButton->setText(m_graphFolder.empty() ? "All folders" : vaultName(m_graphFolder));
  }
  m_surface.requestLayout();
}

void Window::wireDrag(Button& row, const std::string& path) {
  row.setOnPress([this, path](float, float, bool pressed) {
    if (pressed) {
      m_dragSuppress = false;
      m_dragPath = path;
      m_dragging = false;
      m_dragStartX = m_pointerX;
      m_dragStartY = m_pointerY;
    } else {
      finishDrag();
    }
  });
  // The pressed row keeps getting motion while the pointer is elsewhere.
  row.setOnPointerMotion([this](float, float) {
    if (m_dragPath.empty()) {
      return;
    }
    if (!m_dragging && std::hypot(m_pointerX - m_dragStartX, m_pointerY - m_dragStartY) > 6.0F) {
      m_dragging = true;
      m_dragGhost->setVisible(true);
    }
    if (m_dragging) {
      updateDrop();
    }
  });
}

void Window::updateDrop() {
  std::optional<std::string> target;
  float tx = 0.0F;
  float ty = 0.0F;
  Node::absolutePosition(m_tree, tx, ty);
  if (m_tree->visible() && m_pointerX >= tx && m_pointerX < tx + m_tree->width() && m_pointerY >= ty
      && m_pointerY < ty + m_tree->height()) {
    target = std::string{}; // empty space: the top level
    for (const auto& row : m_treeRows) {
      float x = 0.0F;
      float y = 0.0F;
      Node::absolutePosition(row.button, x, y);
      if (m_pointerX >= x && m_pointerX < x + row.button->width() && m_pointerY >= y
          && m_pointerY < y + row.button->height()) {
        target = row.target;
        break;
      }
    }
  }
  // Where it already is, or a folder into itself: nowhere to go.
  if (target && (*target == parentOf(m_dragPath) || *target == m_dragPath || target->starts_with(m_dragPath + "/"))) {
    target.reset();
  }
  m_dropTarget = target;
  const auto current = m_tabs.empty() ? std::string{} : tab().path;
  for (const auto& row : m_treeRows) {
    styleRow(*row.button, row.folder ? (target && row.path == *target) : row.path == current);
  }
  const auto name = m_dragPath.ends_with(".md") ? noteName(m_dragPath) : vaultName(m_dragPath);
  m_dragLabel->setText(!target          ? name
                       : target->empty() ? std::format("{}  →  {}", name, m_vault->name())
                                         : std::format("{}  →  {}", name, vaultName(*target)));
  m_dragGhost->setOpacity(target ? 1.0F : 0.6F);
  m_surface.requestLayout();
}

void Window::finishDrag() {
  if (!m_dragging) {
    m_dragPath.clear();
    return;
  }
  m_dragging = false;
  m_dragSuppress = true;
  m_dragGhost->setVisible(false);
  const auto from = std::exchange(m_dragPath, {});
  const auto target = std::exchange(m_dropTarget, std::nullopt);
  DeferredCall::callLater([this, from, target] {
    if (target) {
      moveItem(from, *target);
    } else {
      refreshTree();
    }
  });
}

void Window::moveItem(const std::string& from, const std::string& folder) {
  saveNow();
  try {
    const auto to = m_vault->move(from, folder);
    if (!folder.empty()) {
      m_collapsed.erase(folder); // show where it went
    }
    moved(from, to);
    showNotice(std::format("Moved to {}.", folder.empty() ? m_vault->name() : folder));
  } catch (const std::exception& error) {
    showNotice(error.what(), true);
    refreshTree();
  }
}

void Window::moved(const std::string& from, const std::string& to) {
  const auto follow = [&from, &to](std::string& path) {
    if (path == from) {
      path = to;
    } else if (path.starts_with(from + "/")) {
      path = to + path.substr(from.size());
    }
  };
  std::map<std::string, Note> notes;
  for (auto& [path, state] : m_notes) {
    auto key = path;
    follow(key);
    notes[key] = std::move(state);
  }
  m_notes = std::move(notes);
  for (auto& open : m_tabs) {
    follow(open.path);
    for (auto& item : open.back) {
      follow(item);
    }
    for (auto& item : open.forward) {
      follow(item);
    }
  }
  std::set<std::string> collapsed;
  for (auto folder : m_collapsed) {
    follow(folder);
    collapsed.insert(folder);
  }
  m_collapsed = std::move(collapsed);
  follow(m_cardsFolder);
  follow(m_graphFolder);
  std::map<std::string, ColorRole> cardColors;
  for (const auto& [path, role] : m_cardColors) {
    auto key = path;
    follow(key);
    cardColors[key] = role;
  }
  m_cardColors = std::move(cardColors);
  std::map<std::string, CardLayout> cardLayouts;
  for (const auto& [path, layout] : m_cardLayouts) {
    auto key = path;
    follow(key);
    cardLayouts[key] = layout;
  }
  m_cardLayouts = std::move(cardLayouts);
  for (auto& path : m_cardOrder) {
    follow(path);
  }
  try {
    if (m_vault->bookmarked(from)) {
      m_vault->setBookmarked(from, false);
      m_vault->setBookmarked(to, true);
    }
  } catch (const std::exception&) {
  }
  m_vault->scan();
  m_fingerprint = m_vault->fingerprint();
  m_shownPath.clear();
  checkViewFolders();
  refreshTree();
  refreshBookmarks();
  rebuildTabs();
  showCurrent();
  saveSettings();
}

void Window::closeMenu() {
  m_menuKind = Menu::None;
  m_subFrame->setVisible(false);
  m_menuDismiss->setVisible(false);
  m_menuFrame->setVisible(false);
  m_surface.requestLayout();
}

} // namespace carnet
