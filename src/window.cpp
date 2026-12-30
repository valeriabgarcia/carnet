#include "window.h"
#include "clipboard.h"

#include "table_view.h"

#include "carnet_config.h"
#include "core/deferred_call.h"
#include "core/input/key_modifiers.h"
#include "manual_layout.h"
#include "render/render_context.h"
#include "ui/builders.h"
#include "ui/controls/context_menu.h"
#include "ui/controls/button.h"
#include "ui/controls/input.h"
#include "cursor-shape-v1-client-protocol.h"
#include "wayland/wayland_connection.h"
#ifdef _WIN32
#include "win32/platform.h"
#endif

#include <glib.h>
#include <json-glib/json-glib.h>

#include <algorithm>
#include <format>
#include <linux/input-event-codes.h>
#include <stdexcept>
#include <utility>
#include <xkbcommon/xkbcommon.h>

namespace fs = std::filesystem;

namespace carnet {
namespace {

void place(Renderer& renderer, Node& node, float x, float y, float width, float height) {
  node.arrange(renderer, {x, y, width, height});
}

std::string paletteHex(ColorRole role) {
  const auto color = resolveColorSpec(colorSpecFromRole(role));
  const auto byte = [](float channel) { return static_cast<int>(std::clamp(channel, 0.0F, 1.0F) * 255 + 0.5F); };
  return std::format("#{:02x}{:02x}{:02x}", byte(color.r), byte(color.g), byte(color.b));
}

fs::path settingsFile() {
  return fs::path(g_get_user_state_dir()) / "carnet/settings.json";
}

std::unique_ptr<Button> iconButton(Button** out, const char* glyph, const char* tooltip, std::function<void()> click) {
  return ui::button({.out = out, .glyph = glyph, .glyphSize = Style::baseGlyphSize,
                     .controlHeight = Style::controlHeightSm, .variant = ButtonVariant::Ghost, .tooltip = tooltip,
                     .minWidth = Style::controlHeightSm, .onClick = std::move(click)});
}

} // namespace

void styleRow(Button& button, bool selected) {
  const auto ink = colorSpecFromRole(ColorRole::OnSurface);
  const auto quiet = colorSpecFromRole(ColorRole::OnSurfaceVariant);
  Button::ButtonPalette palette;
  palette.normal = {selected ? colorSpecFromRole(ColorRole::OnSurface, 0.10F) : clearColorSpec(), clearColorSpec(),
                    selected ? ink : quiet};
  palette.hover = {colorSpecFromRole(ColorRole::OnSurface, selected ? 0.13F : 0.06F), clearColorSpec(), ink};
  palette.pressed = {colorSpecFromRole(ColorRole::OnSurface, 0.16F), clearColorSpec(), ink};
  palette.disabled = {clearColorSpec(), clearColorSpec(), quiet};
  button.setCustomPalette(palette);
}

Window::Window(WaylandConnection& connection, RenderContext& renderer, TextInputService& textInput,
               std::string vault)
    : m_connection(connection), m_renderer(renderer), m_surface(connection) {
  buildScene();
  m_surface.setDebugName("carnet");
  m_surface.setRenderContext(&renderer);
  m_surface.setAnimationManager(&m_animations);
  m_surface.setSceneRoot(m_root.get());
  m_surface.setPrepareFrameCallback([this](bool, bool) { prepareFrame(); });
  m_surface.setConfigureCallback([this](std::uint32_t, std::uint32_t) { m_surface.requestLayout(); });
  if (!m_surface.initialize(nullptr, {.width = 1180, .height = 760, .minWidth = 640, .minHeight = 420,
                                      .title = "Notes", .appId = CARNET_APP_ID})) {
    throw std::runtime_error("could not create the window");
  }
#ifdef _WIN32
  colorCaption();
  m_captionPalette = paletteChanged().connect([this] { colorCaption(); });
#endif
  m_input.setSceneRoot(m_root.get());
  m_input.setTextInputContext(m_surface.wlSurface(), &textInput);
  m_input.setCursorShapeCallback([this](std::uint32_t serial, std::uint32_t shape) {
    m_connection.setCursorShape(serial, shape);
  });
  connection.setPointerEventCallback([this](const PointerEvent& event) { pointer(event); });
  connection.setKeyboardEventCallback([this](const KeyboardEvent& event) { key(event); });
  connection.setKeyboardFocusCallback([this](wl_surface*, bool entered) {
    if (!entered) {
      saveNow();
    }
  });

  // Pictures come from the clipboard and from drops; the clipboard is ours (see clipboard.h).
  m_clipboard = dynamic_cast<Clipboard*>(Input::textClipboard());
  if (m_clipboard) {
    std::weak_ptr<int> lifetime = m_lifetime;
    m_clipboard->setOnDrop([this, lifetime](Picture picture, float x, float y) {
      if (!lifetime.expired()) {
        pictureDropped(std::move(picture), x, y);
      }
    });
  }

  loadSettings();
  if (!vault.empty()) {
    openVault(fs::absolute(vault));
  } else if (!m_knownVaults.empty() && fs::is_directory(m_knownVaults.front())) {
    openVault(m_knownVaults.front());
  } else {
    // No vault yet: start one in ~/Notes, the folder Obsidian suggests too.
    const auto home = fs::path(g_get_home_dir()) / "Notes";
    fs::create_directories(home);
    openVault(home);
  }
  applyFonts();
  // Other apps (Obsidian, sync clients) may change files; look every two seconds.
  m_pollTimer.startRepeating(std::chrono::seconds(2), [this] { pollChanges(); });
}

#ifdef _WIN32
// The title bar Windows draws takes the palette, so it reads as part of the window.
void Window::colorCaption() {
  const auto rgb = [](ColorRole role) {
    return static_cast<std::uint32_t>(std::stoul(paletteHex(role).substr(1), nullptr, 16));
  };
  const auto surface = resolveColorSpec(colorSpecFromRole(ColorRole::Surface));
  win32::setCaptionColor(m_surface.wlSurface(), rgb(ColorRole::Surface), rgb(ColorRole::OnSurface),
                         0.299F * surface.r + 0.587F * surface.g + 0.114F * surface.b < 0.5F);
}
#endif

Window::~Window() {
  saveNow();
  saveSettings();
  m_lifetime.reset();
  m_connection.setPointerEventCallback({});
  m_connection.setKeyboardEventCallback({});
  m_connection.setKeyboardFocusCallback({});
  m_input.setSceneRoot(nullptr);
  m_input.setTextInputContext(nullptr, nullptr);
  m_surface.setSceneRoot(nullptr);
}

md::Colors Window::colors() const {
  return {paletteHex(ColorRole::OnSurface),        paletteHex(ColorRole::OnSurfaceVariant),
          paletteHex(ColorRole::Primary),          paletteHex(ColorRole::Tertiary),
          paletteHex(ColorRole::Secondary),        paletteHex(ColorRole::TertiaryContainer)};
}

void Window::buildScene() {
  m_root = std::make_unique<ManualBox>();
  // The chrome (ribbon, sidebar, tab bar) shares one tone; notes sit on a darker pane.
  m_root->setFill(colorSpecFromRole(ColorRole::SurfaceContainer));
  m_root->setAnimationManager(&m_animations);
  buildMain();
  buildGraph();
  buildCards();
  buildSidebar();
  buildHeader();
  buildRightBar();
  buildResizeHandles();
  m_root->addChild(ui::row({.out = &m_notice, .align = FlexAlign::Center, .padding = Style::spaceMd,
                            .fill = colorSpecFromRole(ColorRole::SurfaceContainerHigh),
                            .styleRadius = Style::radiusLg, .visible = false},
                           ui::label({.out = &m_noticeText, .fontSize = Style::fontSizeBody, .maxLines = 3})));
  m_notice->setZIndex(5);

  auto dismiss = ui::inputArea({.out = &m_menuDismiss, .acceptedButtons = InputArea::buttonMask(BTN_LEFT)
                                                                          | InputArea::buttonMask(BTN_RIGHT),
                                .visible = false, .onPress = [this](const InputArea::PointerData& event) {
                                  if (event.pressed) {
                                    closeMenu();
                                  }
                                }});
  dismiss->setZIndex(10);
  m_root->addChild(std::move(dismiss));
  auto frame = ui::box({.out = &m_menuFrame, .fill = colorSpecFromRole(ColorRole::SurfaceContainerHigh),
                        .styleRadius = Style::radiusLg, .visible = false});
  frame->setZIndex(11);
  auto menu = std::make_unique<ContextMenuControl>();
  m_menu = menu.get();
  menu->setCompact(true);
  menu->setMenuWidth(250.0F);
  frame->addChild(std::move(menu));
  m_root->addChild(std::move(frame));
  auto subFrame = ui::box({.out = &m_subFrame, .fill = colorSpecFromRole(ColorRole::SurfaceContainerHigh),
                           .styleRadius = Style::radiusLg, .visible = false});
  subFrame->setZIndex(12);
  auto subMenu = std::make_unique<ContextMenuControl>();
  m_subMenu = subMenu.get();
  subMenu->setCompact(true);
  subMenu->setMenuWidth(220.0F);
  subFrame->addChild(std::move(subMenu));
  m_root->addChild(std::move(subFrame));
  buildDialogs();
}

void Window::resizeSidebar(int side, float width) {
  const float window = static_cast<float>(m_surface.width());
  if (side == 0) {
    sidebarWidth = std::clamp(width, 180.0F, std::max(180.0F, std::min(560.0F, window * 0.45F)));
  } else {
    rightWidth = std::clamp(width, 200.0F, std::max(200.0F, std::min(520.0F, window * 0.4F)));
  }
  m_surface.requestLayout();
}

void Window::buildResizeHandles() {
  // As in Luciole: a thin handle on the inner edge; the pointer's place during a drag is the
  // handle's own position plus the pointer's offset in it.
  for (int side = 0; side < 2; ++side) {
    m_root->addChild(ui::inputArea({
        .out = &m_resizeHandles[side], .acceptedButtons = InputArea::buttonMask(BTN_LEFT),
        .cursorShape = WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_COL_RESIZE,
        .tooltip = side == 0 ? "Drag to resize the sidebar" : "Drag to resize",
        .onEnter = [this, side](const InputArea::PointerData&) {
          m_resizeLines[side]->setVisible(true);
          m_surface.requestRedraw();
        },
        .onLeave = [this, side] {
          if (m_resizing != side) {
            m_resizeLines[side]->setVisible(false);
            m_surface.requestRedraw();
          }
        },
        .onMotion = [this, side](const InputArea::PointerData& pointer) {
          if (m_resizing != side) {
            return;
          }
          float x = 0.0F;
          float y = 0.0F;
          Node::absolutePosition(m_resizeHandles[side], x, y);
          const float delta = (x + pointer.localX - m_resizePressX) * (side == 0 ? 1.0F : -1.0F);
          resizeSidebar(side, m_resizeStartWidth + delta);
        },
        .onPress = [this, side](const InputArea::PointerData& pointer) {
          if (pointer.pressed) {
            float x = 0.0F;
            float y = 0.0F;
            Node::absolutePosition(m_resizeHandles[side], x, y);
            m_resizePressX = x + pointer.localX;
            m_resizeStartWidth = side == 0 ? sidebarWidth : rightWidth;
            m_resizing = side;
          } else if (m_resizing == side) {
            m_resizing = -1;
            m_resizeLines[side]->setVisible(false);
            saveSettings();
          }
          m_surface.requestLayout();
        },
        .configure = [this, side](InputArea& handle) {
          handle.addChild(ui::box({.out = &m_resizeLines[side], .fill = colorSpecFromRole(ColorRole::Primary, 0.7F),
                                   .visible = false}));
        },
    }));
    m_resizeHandles[side]->setZIndex(6);
  }
}

void Window::buildHeader() {
  auto header = ui::box({.out = &m_header, .fill = clearColorSpec()});
  header->addChild(iconButton(&m_sidebarButton, "layout-sidebar", "Toggle sidebar",
                              [this] { setSidebar(!m_sidebarOpen); }));
  const char* glyphs[] = {"folder", "search", "bookmark"};
  const char* tips[] = {"Files", "Search (Ctrl+Shift+F)", "Bookmarks"};
  for (int i = 0; i < 3; ++i) {
    header->addChild(iconButton(&m_panelButtons[i], glyphs[i], tips[i], [this, i] {
      setSidebar(true);
      setPanel(static_cast<Panel>(i));
    }));
  }
  header->addChild(ui::row({.out = &m_tabStrip, .align = FlexAlign::Center, .gap = Style::spaceXs}));
  m_tabStrip->setClipChildren(true); // never over the buttons at the right
  header->addChild(iconButton(&m_newTabButton, "plus", "New tab (Ctrl+T)", [this] {
    DeferredCall::callLater([this] { newTab(); });
  }));
  m_root->addChild(std::move(header));
  // The ribbon: one click to the things used most, like Obsidian's left bar.
  auto ribbon = ui::column({.out = &m_ribbon, .align = FlexAlign::Center, .gap = Style::spaceXs,
                            .paddingV = Style::spaceSm, .fill = clearColorSpec()});
  // First the file actions, then the views.
  ribbon->addChild(iconButton(nullptr, "file-plus", "New note (Ctrl+N)", [this] { newNote(); }));
  ribbon->addChild(iconButton(nullptr, "folder-plus", "New folder", [this] { openDialog(Dialog::NewFolder); }));
  ribbon->addChild(iconButton(nullptr, "fold", "Collapse all folders", [this] {
    for (const auto& entry : m_vault->entries()) {
      if (entry.folder) {
        m_collapsed.insert(entry.path);
      }
    }
    saveSettings();
    DeferredCall::callLater([this] { refreshTree(); });
  }));
  ribbon->addChild(ui::box({.fill = colorSpecFromRole(ColorRole::OnSurface, 0.12F), .width = 20.0F, .height = 1.0F}));
  ribbon->addChild(iconButton(nullptr, "files", "Quick switcher (Ctrl+O)",
                              [this] { openDialog(Dialog::Switcher); }));
  ribbon->addChild(iconButton(nullptr, "affiliate", "Graph view", [this] { openGraph(); }));
  ribbon->addChild(iconButton(nullptr, "layout-grid", "Cards View", [this] { openCards(); }));
  ribbon->addChild(iconButton(nullptr, "command", "Command palette (Ctrl+P)",
                              [this] { openDialog(Dialog::Commands); }));
  // Settings sits at the bottom of the ribbon, which stays when the sidebar is hidden.
  ribbon->addChild(ui::box({.fill = clearColorSpec(), .flexGrow = 1.0F}));
  ribbon->addChild(iconButton(nullptr, "settings", "Settings", [this] { openDialog(Dialog::Settings); }));
  m_root->addChild(std::move(ribbon));
}

void Window::buildMain() {
  m_root->addChild(ui::box({.out = &m_pane, .fill = colorSpecFromRole(ColorRole::Surface)}));
  m_pane->setStyleRadii(Radii(Style::radiusLg, 0.0F, 0.0F, 0.0F));

  // The editor: plain Markdown with colours; the text stays exactly what is on disk.
  auto layer = std::make_unique<ManualBox>();
  m_editorLayer = layer.get();
  m_editorLayer->setClipChildren(true);
  m_editorLayer->setFill(clearColorSpec()); // a Box is opaque by default: this was the black editor
  auto editor = std::make_unique<Input>();
  m_editor = editor.get();
  editor->setMultiline(true);
  editor->setWrap(true);
  editor->setFrameVisible(false);
  editor->setSurfaceOpacity(0.0F); // the pane shows through, the same as in reading view
  editor->setHorizontalPadding(Style::spaceSm);
  editor->setLineEnding("\n");
  editor->setHighlight([this](std::string_view text, std::size_t from, std::size_t to) {
    return md::highlight(text, colors(), from, to);
  });
  editor->setOnChange([this](const std::string& text) { edited(text); });
  m_editorLayer->addChild(std::move(editor));
  m_root->addChild(std::move(layer));

  auto reader = std::make_unique<ScrollView>();
  m_reader = reader.get();
  reader->setFill(clearColorSpec());
  reader->setRadius(0);
  reader->setViewportPaddingV(Style::spaceLg);
  reader->content()->setAlign(FlexAlign::Stretch);
  reader->content()->setGap(Style::spaceSm);
  m_root->addChild(std::move(reader));
  setupReaderInput();
  auto table = std::make_unique<TableView>();
  m_table = table.get();
  m_table->setVisible(false);
  m_root->addChild(std::move(table));

  auto action = [](const char* text, const char* glyph, const char* keys, std::function<void()> click) {
    return ui::row({.align = FlexAlign::Center, .gap = Style::spaceSm},
                   ui::button({.text = text, .glyph = glyph, .glyphSize = Style::baseGlyphSize,
                               .controlHeight = Style::controlHeightSm, .variant = ButtonVariant::Outline,
                               .minWidth = 200.0F, .onClick = std::move(click)}),
                   ui::label({.text = keys, .fontSize = Style::fontSizeCaption,
                              .color = colorSpecFromRole(ColorRole::OnSurfaceVariant), .width = 64.0F}));
  };
  m_root->addChild(ui::column(
      {.out = &m_welcome, .align = FlexAlign::Start, .gap = Style::spaceSm, .visible = false},
      action("New note", "file-plus", "Ctrl+N", [this] { newNote(); }),
      action("Go to file", "search", "Ctrl+O", [this] { openDialog(Dialog::Switcher); }),
      action("Close tab", "x", "Ctrl+W", [this] { DeferredCall::callLater([this] { closeTab(m_selected); }); })));

  auto nav = ui::row({.out = &m_nav, .align = FlexAlign::Center, .gap = Style::spaceXs,
                      .paddingH = Style::spaceSm});
  nav->addChild(iconButton(&m_backButton, "arrow-left", "Back (Alt+←)", [this] { goBack(false); }));
  nav->addChild(iconButton(&m_forwardButton, "arrow-right", "Forward (Alt+→)", [this] { goBack(true); }));
  nav->addChild(ui::label({.out = &m_breadcrumb, .fontSize = Style::fontSizeCaption,
                           .color = colorSpecFromRole(ColorRole::OnSurfaceVariant), .maxLines = 1,
                           .textAlign = TextAlign::Center, .ellipsize = TextEllipsize::End, .flexGrow = 1.0F}));
  nav->addChild(iconButton(&m_findButton, "search", "Find in note (Ctrl+F)", [this] { setFind(!m_findOpen); }));
  nav->addChild(iconButton(&m_modeButton, "book", "Reading view (Ctrl+E)", [this] {
    setMode(tab().mode == Mode::Edit ? Mode::Read : Mode::Edit);
  }));
  m_root->addChild(std::move(nav));
  buildFind();
  m_root->addChild(ui::box({.out = &m_statusBox, .fill = colorSpecFromRole(ColorRole::SurfaceContainer)}));
  m_statusBox->setStyleRadii(Radii(Style::radiusMd, 0.0F, 0.0F, 0.0F));
  m_root->addChild(ui::label({.out = &m_status, .fontSize = Style::fontSizeCaption, .fontFeatures = "tnum=1",
                              .color = colorSpecFromRole(ColorRole::OnSurfaceVariant), .maxLines = 1}));
}

void Window::prepareFrame() {
  auto& renderer = m_surface.renderTarget().renderer();
  const auto width = static_cast<float>(m_surface.width());
  const auto height = static_cast<float>(m_surface.height());
  m_root->arrange(renderer, {0, 0, width, height});
  const float button = Style::controlHeightSm;
  const float pad = Style::spaceSm;
  const float fullSide = std::min(sidebarWidth, width * 0.5F);
  const float side = fullSide * m_sidebarProgress;
  const float left = ribbonWidth + side;

  // Header: sidebar toggle and panel buttons above the sidebar, tabs above the notes.
  place(renderer, *m_header, 0, 0, width, headerHeight);
  const float buttonY = (headerHeight - button) / 2;
  place(renderer, *m_sidebarButton, (ribbonWidth - button) / 2, buttonY, button, button);
  for (int i = 0; i < 3; ++i) {
    m_panelButtons[i]->setVisible(m_sidebarOpen);
    m_panelButtons[i]->setSelected(m_sidebarOpen && static_cast<int>(m_panel) == i);
    place(renderer, *m_panelButtons[i], ribbonWidth + pad + i * (button + 2.0F), buttonY, button, button);
  }
  // Right side of the header: the tabs menu, the right sidebar's panel icons, its toggle.
  const float rightSide = rightWidth * m_rightProgress;
  place(renderer, *m_rightToggle, width - pad - button, buttonY, button, button);
  m_rightToggle->setSelected(m_rightOpen);
  for (int i = 0; i < 5; ++i) {
    m_rightButtons[i]->setVisible(m_rightProgress > 0.6F);
    place(renderer, *m_rightButtons[i], width - rightSide + pad + i * (button + 2.0F), buttonY, button, button);
  }
  const float menuX = m_rightProgress > 0.0F ? width - rightSide - pad - button : width - 2 * (pad + button);
  place(renderer, *m_tabsMenuButton, menuX, buttonY, button, button);
  const float tabsLeft = left + pad;
  const float tabsRight = menuX - pad - button - pad;
  // Tabs share the room: each shrinks as more open, down to a narrow pill.
  {
    const float room = std::max(1.0F, tabsRight - tabsLeft);
    const float each = std::clamp(room / static_cast<float>(std::max<std::size_t>(1, m_tabs.size())) - Style::spaceXs,
                                  84.0F, 176.0F);
    if (std::abs(each - m_tabWidth) > 1.0F) {
      m_tabWidth = each;
      DeferredCall::callLater([this] { rebuildTabs(); });
    }
  }
  const auto tabsSize = m_tabStrip->measure(renderer, {.maxWidth = std::max(1.0F, tabsRight - tabsLeft)});
  const float tabsWidth = std::min(tabsSize.width, std::max(1.0F, tabsRight - tabsLeft));
  place(renderer, *m_tabStrip, tabsLeft, (headerHeight - tabsSize.height) / 2, tabsWidth, tabsSize.height);
  place(renderer, *m_newTabButton, tabsLeft + tabsWidth + 2.0F, buttonY, button, button);
  place(renderer, *m_ribbon, 0, headerHeight, ribbonWidth, height - headerHeight);
  m_sidebar->setVisible(side > 0.5F);

  if (side > 0.5F) {
    // The sidebar slides: its contents keep their full width and the box clips them.
    place(renderer, *m_sidebar, ribbonWidth, headerHeight, side, height - headerHeight);
    place(renderer, *m_divider, ribbonWidth, headerHeight + Style::spaceSm, 1.0F, height - headerHeight - 2 * Style::spaceSm);
    // window_sidebar.cpp lays out the inside through the same rectangle.
    const float h = height - headerHeight;
    const float tools = 40.0F;
    const float sideBefore = side;
    {
      const float side = fullSide; // inner layout at full width
      (void)sideBefore;
    const float footer = 46.0F;
    // Files and bookmarks start at the top; the file actions live in the ribbon.
    const float listTop = Style::spaceXs;
    for (ScrollView* list : {m_tree, m_bookmarkList}) {
      place(renderer, *list, 0, listTop, sideBefore, std::max(1.0F, h - listTop - footer));
      list->setFrameSize(sideBefore, std::max(1.0F, h - listTop - footer));
    }
    place(renderer, *m_searchInput, pad, (tools - button) / 2 + 2.0F, side - 2 * pad, button);
    place(renderer, *m_searchResults, 0, tools, sideBefore, std::max(1.0F, h - tools - footer));
    m_searchResults->setFrameSize(sideBefore, std::max(1.0F, h - tools - footer));
    place(renderer, *m_vaultButton, pad, h - footer + (footer - button) / 2, side - 3 * pad - button, button);
    place(renderer, *m_helpButton, side - pad - button, h - footer + (footer - button) / 2, button, button);
    }
  }

  // The note: navigation row, then the editor or reader at a readable width, then counts.
  const float mainWidth = std::max(1.0F, width - left - rightSide);
  m_rightBar->setVisible(rightSide > 0.5F);
  m_rightDivider->setVisible(rightSide > 0.5F);
  if (rightSide > 0.5F) {
    place(renderer, *m_rightBar, width - rightSide, headerHeight, rightSide, height - headerHeight);
    const bool tools = m_rightAllNotes || m_rightPanel == RightPanel::Tags || m_rightPanel == RightPanel::Properties;
    const float toolsHeight = tools ? 40.0F : 0.0F;
    m_rightTools->setVisible(tools);
    if (tools) {
      place(renderer, *m_rightTools, Style::spaceMd, 0, rightSide - 2 * Style::spaceMd, toolsHeight);
    }
    place(renderer, *m_rightList, 0, toolsHeight, rightSide, height - headerHeight - toolsHeight);
    m_rightList->setFrameSize(rightSide, height - headerHeight - toolsHeight);
    place(renderer, *m_rightDivider, width - rightSide, headerHeight + Style::spaceSm, 1.0F,
          height - headerHeight - 2 * Style::spaceSm);
  }
  // Rounded where the pane meets the chrome: top left always, top right when the right bar shows.
  m_pane->setStyleRadii(Radii(Style::radiusLg, rightSide > 0.5F ? Style::radiusLg : 0.0F, 0.0F, 0.0F));
  place(renderer, *m_pane, left, headerHeight, mainWidth, height - headerHeight);
  place(renderer, *m_nav, left, headerHeight, mainWidth, navHeight);
  float bodyTop = headerHeight + navHeight;
  if (m_findBar->visible()) {
    const float barWidth = std::min(readableWidth, mainWidth - 2 * Style::spaceLg);
    place(renderer, *m_findBar, left + (mainWidth - barWidth) / 2, bodyTop, barWidth, findHeight);
    bodyTop += findHeight + Style::spaceXs;
  }
  const float bodyHeight = std::max(1.0F, height - bodyTop - statusHeight);
  const float column = std::min(m_readableLine ? readableWidth : 100000.0F, mainWidth - 2 * Style::spaceLg);
  const float columnLeft = left + (mainWidth - column) / 2;
  place(renderer, *m_editorLayer, left, bodyTop, mainWidth, bodyHeight);
  // Both views span the pane, so their scrollbars sit at its right edge; the text is centred
  // by padding inside them instead.
  (void)columnLeft;
  const float sidePad = std::max(Style::spaceLg, (mainWidth - column) / 2);
  place(renderer, *m_editor, 0, 0, mainWidth, bodyHeight);
  m_editor->setHorizontalPadding(sidePad);
  m_reader->setViewportPaddingH(Style::spaceSm);
  m_reader->content()->setPadding(0.0F, sidePad - Style::spaceSm, 0.0F, sidePad - Style::spaceSm);
  place(renderer, *m_reader, left, bodyTop, mainWidth, bodyHeight);
  m_reader->setFrameSize(mainWidth, bodyHeight);
  if (m_readerScroll && m_reader->visible()) {
    m_reader->setScrollOffset(*m_readerScroll); // after a rebuild of the same note, where it was
    m_readerScroll.reset();
  }
  fitReader(column);
  m_selection.relayout(renderer);
  if (m_findPending && m_reader->visible()) {
    m_findPending = false;
    updateFind(std::exchange(m_findSelect, false));
  }
  if (m_table->visible()) {
    // A table uses the pane's full width: its columns need the room more than a line of text.
    place(renderer, *m_table, left + Style::spaceLg, bodyTop + Style::spaceSm,
          std::max(1.0F, mainWidth - 2 * Style::spaceLg), std::max(1.0F, bodyHeight - Style::spaceSm));
  }
  // Resize handles on the inner edge of each open sidebar, once it has finished sliding.
  {
    const float edges[2] = {left, width - rightSide};
    const bool shown[2] = {m_sidebarOpen && m_sidebarProgress >= 1.0F, m_rightOpen && m_rightProgress >= 1.0F};
    for (int i = 0; i < 2; ++i) {
      m_resizeHandles[i]->setVisible(shown[i]);
      if (shown[i]) {
        place(renderer, *m_resizeHandles[i], edges[i] - 4.0F, headerHeight, 8.0F, height - headerHeight);
        place(renderer, *m_resizeLines[i], 3.0F, 0.0F, 2.0F, height - headerHeight);
      }
    }
  }
  if (m_graphLayer->visible()) {
    layoutGraph(renderer, left, headerHeight, mainWidth, height - headerHeight);
  }
  if (m_cardsLayer->visible()) {
    layoutCards(renderer, left, headerHeight, mainWidth, height - headerHeight);
  }
  if (m_welcome->visible()) {
    const auto size = m_welcome->measure(renderer, {});
    place(renderer, *m_welcome, left + (mainWidth - size.width) / 2, bodyTop + (bodyHeight - size.height) / 2,
          size.width, size.height);
  }
  m_status->measure(renderer);
  m_statusBox->setVisible(!m_status->text().empty());
  const float pillWidth = m_status->width() + 2 * Style::spaceMd;
  const float paneRight = left + mainWidth;
  place(renderer, *m_statusBox, paneRight - pillWidth, height - statusHeight, pillWidth, statusHeight);
  place(renderer, *m_status, paneRight - pillWidth + Style::spaceMd,
        height - statusHeight + (statusHeight - m_status->height()) / 2, m_status->width(), m_status->height());

  if (m_notice->visible()) {
    const auto size = m_notice->measure(renderer, {.maxWidth = std::min(520.0F, mainWidth - 2 * Style::spaceLg)});
    place(renderer, *m_notice, left + (mainWidth - size.width) / 2, height - size.height - statusHeight - pad,
          size.width, size.height);
  }
  if (m_dragGhost->visible()) {
    const auto size = m_dragGhost->measure(renderer, {.maxWidth = 360.0F});
    place(renderer, *m_dragGhost, std::min(m_pointerX + 14.0F, width - size.width - pad), m_pointerY + 10.0F,
          size.width, size.height);
  }
  if (m_menuFrame->visible()) {
    const float menuWidth = 250.0F;
    const float menuHeight = m_menu->preferredHeight();
    place(renderer, *m_menuDismiss, 0, 0, width, height);
    const bool alignRight = m_menuKind == Menu::Note || m_menuKind == Menu::Tabs;
    const float x = std::clamp(m_menuX - (alignRight ? menuWidth : 0.0F), pad, width - menuWidth - pad);
    const float y = m_menuKind == Menu::Vault ? m_menuY - menuHeight - 4.0F : m_menuY;
    m_menuFrameX = x;
    m_menuFrameY = std::clamp(y, pad, std::max(pad, height - menuHeight - pad));
    place(renderer, *m_menuFrame, m_menuFrameX, m_menuFrameY, menuWidth, menuHeight);
    place(renderer, *m_menu, 0, 0, menuWidth, menuHeight);
    if (m_subFrame->visible()) {
      const float subWidth = 220.0F;
      const float subHeight = m_subMenu->preferredHeight();
      // To the right of the menu, or to its left when there is no room.
      float subX = m_menuFrameX + menuWidth + 4.0F;
      if (subX + subWidth > width - pad) {
        subX = m_menuFrameX - subWidth - 4.0F;
      }
      const float subY = std::clamp(m_menuFrameY + m_subRowY - 18.0F, pad, std::max(pad, height - subHeight - pad));
      place(renderer, *m_subFrame, subX, subY, subWidth, subHeight);
      place(renderer, *m_subMenu, 0, 0, subWidth, subHeight);
    }
  }
  if (m_shade->visible()) {
    place(renderer, *m_shade, 0, 0, width, height);
    place(renderer, *m_shade->children().front(), 0, 0, width, height);
    const float dialog = std::min(width - 2 * Style::spaceMd, 560.0F);
    const bool pickerRows = m_dialogKind == Dialog::Switcher || m_dialogKind == Dialog::Commands
                            || m_dialogKind == Dialog::FontPicker || m_dialogKind == Dialog::Settings
                            || m_dialogKind == Dialog::Shortcuts;
    if (pickerRows) {
      // Show only the rows that fit; the rest scroll in with the arrows or the wheel.
      const float top = height * 0.12F;
      const float chrome = Style::controlHeight + 2 * Style::spaceLg + Style::spaceMd;
      const float rowHeight = Style::controlHeightSm + 1.0F;
      const auto fit = static_cast<std::size_t>(std::max(3.0F, (height - top - pad - chrome) / rowHeight));
      if (fit != m_visibleRows) {
        m_visibleRows = fit;
        showRowWindow();
      }
    }
    m_dialogText->setMaxWidth(dialog - 2 * Style::spaceLg);
    const auto size = m_dialog->measure(renderer, {.minWidth = dialog, .maxWidth = dialog});
    // Pickers sit near the top like Obsidian's; questions sit in the middle.
    const bool picker = m_dialogKind == Dialog::Switcher || m_dialogKind == Dialog::Commands;
    place(renderer, *m_dialog, (width - dialog) / 2,
          picker ? height * 0.12F : std::max(pad, (height - size.height) / 2), dialog, size.height);
  }
}

void Window::pointer(const PointerEvent& event) {
  if (event.surface && event.surface != m_surface.wlSurface()) {
    return;
  }
  const auto x = static_cast<float>(event.sx);
  const auto y = static_cast<float>(event.sy);
  m_pointerX = x;
  m_pointerY = y;
  switch (event.type) {
  case PointerEvent::Type::Enter: m_input.pointerEnter(x, y, event.serial); break;
  case PointerEvent::Type::Leave: m_input.pointerLeave(); break;
  case PointerEvent::Type::Motion: m_input.pointerMotion(x, y, event.serial); break;
  case PointerEvent::Type::Button:
    // Middle click on a tab closes it, as in browsers.
    if (event.button == BTN_MIDDLE && event.pressed && !m_shade->visible() && !m_menuFrame->visible()) {
      const auto& chips = m_tabStrip->children();
      for (std::size_t i = 0; i < chips.size() && i < m_tabs.size(); ++i) {
        Node* chip = chips[i].get();
        float cx = 0.0F;
        float cy = 0.0F;
        Node::absolutePosition(chip, cx, cy);
        if (chip->visible() && x >= cx && x < cx + chip->width() && y >= cy && y < cy + chip->height()) {
          DeferredCall::callLater([this, i] { closeTab(i); });
          return;
        }
      }
    }
    if (event.button == BTN_RIGHT && event.pressed && !m_shade->visible() && !m_menuFrame->visible()
        && m_editorLayer->visible() && m_editor->enabled()) {
      float ex = 0.0F;
      float ey = 0.0F;
      Node::absolutePosition(m_editorLayer, ex, ey);
      if (x >= ex && y >= ey && x < ex + m_editorLayer->width() && y < ey + m_editorLayer->height()) {
        m_input.setFocus(m_editor->inputArea());
        openEditorMenu(x, y);
        break;
      }
    }
    if (!m_input.pointerButton(x, y, event.button, event.pressed, event.serial, event.time, event.touch)
        && event.button == BTN_LEFT && event.pressed && y < headerHeight && !m_shade->visible()) {
      m_surface.beginMove(event.serial);
    }
    break;
  case PointerEvent::Type::Axis:
    if (m_shade->visible() && event.axis == 0 && m_choiceRows.size() > m_visibleRows) {
      // The wheel scrolls the picker's rows.
      const int step = event.axisValue > 0 ? 1 : -1;
      m_rowOffset = static_cast<std::size_t>(std::max(0, static_cast<int>(m_rowOffset) + step));
      showRowWindow();
      break;
    }
    m_input.pointerAxis(x, y, event.axis, event.axisSource, event.axisValue, event.axisDiscrete, event.axisValue120,
                        event.axisLines, event.axisGestureSerial);
    break;
  }
}

bool Window::shortcut(const KeyboardEvent& event) {
  const bool ctrl = (event.modifiers & KeyMod::Ctrl) != 0;
  const bool shift = (event.modifiers & KeyMod::Shift) != 0;
  const bool alt = (event.modifiers & KeyMod::Alt) != 0;
  const auto sym = xkb_keysym_to_lower(event.sym);
  if (event.repeat) {
    return false;
  }
  if (ctrl && !alt) {
    switch (sym) {
    case XKB_KEY_n: newNote(); return true;
    case XKB_KEY_o: openDialog(Dialog::Switcher); return true;
    case XKB_KEY_p: openDialog(Dialog::Commands); return true;
    case XKB_KEY_e: setMode(tab().mode == Mode::Edit ? Mode::Read : Mode::Edit); return true;
    case XKB_KEY_v: return !shift && pastePicture(); // text is pasted by the editor itself
    case XKB_KEY_t: newTab(); return true;
    case XKB_KEY_w: closeTab(m_selected); return true;
    case XKB_KEY_q: m_surface.close(); return true;
    case XKB_KEY_s: saveNow(); return true;
    case XKB_KEY_g: openGraph(); return true;
    case XKB_KEY_c:
      if (shift) {
        openCards();
        return true;
      }
      if (tableFocused()) {
        return m_table->key(event.sym, event.modifiers);
      }
      return readerFocused() && copySelection();
    case XKB_KEY_a:
      if (!shift && readerFocused()) {
        m_selection.selectAll(m_surface.renderTarget().renderer());
        m_surface.requestLayout();
        return true;
      }
      return false;
    case XKB_KEY_f:
      if (shift) {
        setSidebar(true);
        setPanel(Panel::Search);
      } else {
        setFind(true);
      }
      return true;
    case XKB_KEY_Tab:
    case XKB_KEY_ISO_Left_Tab:
      if (m_tabs.size() > 1) {
        const bool back = shift || sym == XKB_KEY_ISO_Left_Tab;
        selectTab((m_selected + (back ? m_tabs.size() - 1 : 1)) % m_tabs.size());
      }
      return true;
    default: return false;
    }
  }
  if (alt && (event.sym == XKB_KEY_Left || event.sym == XKB_KEY_Right)) {
    goBack(event.sym == XKB_KEY_Right);
    return true;
  }
  switch (event.sym) {
  case XKB_KEY_F1: openDialog(Dialog::Shortcuts); return true;
  case XKB_KEY_F10: openDialog(Dialog::Commands); return true;
  case XKB_KEY_F11: m_surface.toggleFullscreen(); return true;
  default: return false;
  }
}

void Window::key(const KeyboardEvent& event) {
  if (!event.pressed) {
    m_input.keyEvent(event.sym, event.utf32, event.modifiers, false, event.preedit);
    return;
  }
  if (m_menuFrame->visible()) {
    // With a submenu open, the keys drive it; Left goes back to the menu.
    auto* menu = m_subFrame->visible() ? m_subMenu : m_menu;
    if (event.sym == XKB_KEY_Escape) {
      closeMenu();
    } else if (event.sym == XKB_KEY_Left && m_subFrame->visible()) {
      m_subFrame->setVisible(false);
      m_surface.requestLayout();
    } else if (event.sym == XKB_KEY_Up || event.sym == XKB_KEY_Down) {
      menu->moveHighlight(event.sym == XKB_KEY_Up ? -1 : 1);
    } else if ((event.sym == XKB_KEY_Return || event.sym == XKB_KEY_space || event.sym == XKB_KEY_Right) && !event.repeat) {
      menu->activateHighlighted();
    }
    return;
  }
  if (m_shade->visible()) {
    if (event.sym == XKB_KEY_Escape) {
      closeDialog();
    } else if (event.sym == XKB_KEY_Up || event.sym == XKB_KEY_Down) {
      moveHighlight(event.sym == XKB_KEY_Up ? -1 : 1);
    } else if (event.sym == XKB_KEY_Return || event.sym == XKB_KEY_KP_Enter) {
      confirmDialog();
    } else {
      m_input.keyEvent(event.sym, event.utf32, event.modifiers, true, event.preedit);
    }
    return;
  }
  if (findKey(event) || shortcut(event)) {
    return;
  }
  if (event.sym == XKB_KEY_Escape && m_surface.fullscreen()) {
    m_surface.toggleFullscreen();
    return;
  }
  if (tableFocused() && m_table->key(event.sym, event.modifiers)) {
    return;
  }
  m_input.keyEvent(event.sym, event.utf32, event.modifiers, true, event.preedit);
}

void Window::setSidebar(bool open) {
  if (open == m_sidebarOpen) {
    return;
  }
  m_sidebarOpen = open;
  saveSettings();
  // Slide rather than jump, like Obsidian's sidebar.
  m_animations.animate(m_sidebarProgress, open ? 1.0F : 0.0F, 180.0F, Easing::EaseOutCubic,
                       [this](float value) {
                         m_sidebarProgress = value;
                         m_surface.requestLayout();
                       },
                       {}, &m_sidebarProgress);
}

void Window::fadeIn(Node& node) {
  node.setOpacity(0.0F);
  m_animations.animate(0.0F, 1.0F, 140.0F, Easing::EaseOutQuad, [this, &node](float value) {
    node.setOpacity(value);
    m_surface.requestRedraw();
  }, {}, &node);
}

void Window::applyFonts() {
  m_editor->setFontFamily(m_editorFont);
  m_editor->setFontSize(m_editorSize);
  m_editor->refreshHighlight();
  m_shownPath.clear();
  if (!m_tabs.empty()) {
    showCurrent();
  }
}

void Window::openVault(const fs::path& root) {
  saveNow();
  m_vault = std::make_unique<Vault>(root);
  m_vault->scan();
  m_fingerprint = m_vault->fingerprint();
  m_notes.clear();
  const auto key = root.string();
  std::erase(m_knownVaults, key);
  m_knownVaults.insert(m_knownVaults.begin(), key);
  m_vaultButton->setText(m_vault->name());
  // Restore this vault's tabs from the last session.
  m_tabs.clear();
  m_selected = 0;
  m_shownPath.clear();
  m_cardsFolder.clear();
  m_graphFolder.clear();
  m_cardColors.clear();
  m_cardLayouts.clear();
  m_cardOrder.clear();
  if (JsonParser* parser = json_parser_new(); json_parser_load_from_file(parser, settingsFile().string().c_str(), nullptr)) {
    JsonNode* node = json_parser_get_root(parser);
    JsonObject* object = node && JSON_NODE_HOLDS_OBJECT(node) ? json_node_get_object(node) : nullptr;
    JsonObject* sessions = object && json_object_has_member(object, "sessions")
                               ? json_object_get_object_member(object, "sessions") : nullptr;
    if (sessions && json_object_has_member(sessions, key.c_str())) {
      JsonObject* session = json_object_get_object_member(sessions, key.c_str());
      JsonArray* tabs = json_object_has_member(session, "tabs") ? json_object_get_array_member(session, "tabs")
                                                                : nullptr;
      for (guint i = 0; tabs && i < json_array_get_length(tabs); ++i) {
        JsonObject* saved = json_array_get_object_element(tabs, i);
        Tab restored;
        restored.path = json_object_get_string_member_with_default(saved, "path", "");
        restored.mode = json_object_get_boolean_member_with_default(saved, "reading", false) ? Mode::Read : Mode::Edit;
        if (restored.path.empty() || specialTab(restored.path) || m_vault->exists(restored.path)) {
          m_tabs.push_back(std::move(restored));
        }
      }
      m_selected = static_cast<std::size_t>(json_object_get_int_member_with_default(session, "selected", 0));
      m_cardsFolder = json_object_get_string_member_with_default(session, "cardsFolder", "");
      m_graphFolder = json_object_get_string_member_with_default(session, "graphFolder", "");
      // Card colours, dropping notes that no longer exist.
      if (json_object_has_member(session, "cardColors")) {
        JsonObject* colors = json_object_get_object_member(session, "cardColors");
        GList* members = colors ? json_object_get_members(colors) : nullptr;
        for (GList* item = members; item; item = item->next) {
          const auto* path = static_cast<const char*>(item->data);
          const auto role = cardColorFromName(json_object_get_string_member_with_default(colors, path, ""));
          if (role && m_vault->exists(path)) {
            m_cardColors[path] = *role;
          }
        }
        g_list_free(members);
      }
      // Card sizes and order, dropping notes that no longer exist.
      if (json_object_has_member(session, "cardLayouts")) {
        JsonObject* layouts = json_object_get_object_member(session, "cardLayouts");
        GList* members = layouts ? json_object_get_members(layouts) : nullptr;
        for (GList* item = members; item; item = item->next) {
          const auto* path = static_cast<const char*>(item->data);
          JsonNode* value = json_object_get_member(layouts, path);
          if (!value || !JSON_NODE_HOLDS_OBJECT(value) || !m_vault->exists(path)) {
            continue;
          }
          JsonObject* saved = json_node_get_object(value);
          const CardLayout layout{
              .span = static_cast<int>(std::clamp<gint64>(json_object_get_int_member_with_default(saved, "span", 1), 1, 12)),
              .height = static_cast<float>(std::max<gint64>(0, json_object_get_int_member_with_default(saved, "height", 0)))};
          if (layout.span > 1 || layout.height > 0.0F) {
            m_cardLayouts[path] = layout;
          }
        }
        g_list_free(members);
      }
      if (json_object_has_member(session, "cardOrder")) {
        JsonArray* order = json_object_get_array_member(session, "cardOrder");
        for (guint i = 0; order && i < json_array_get_length(order); ++i) {
          const char* path = json_array_get_string_element(order, i);
          if (path && m_vault->exists(path)) {
            m_cardOrder.emplace_back(path);
          }
        }
      }
      m_noteMode = json_object_get_boolean_member_with_default(session, "noteReading", false) ? Mode::Read
                                                                                              : Mode::Edit;
    }
    g_object_unref(parser);
  } else {
    g_object_unref(parser);
  }
  if (m_tabs.empty()) {
    m_tabs.push_back({});
  }
  m_selected = std::min(m_selected, m_tabs.size() - 1);
  checkViewFolders();
  refreshTree();
  refreshBookmarks();
  refreshSearch();
  rebuildTabs();
  showCurrent();
  saveSettings();
}

std::string tildePath(const fs::path& path) {
  const std::string home = g_get_home_dir();
  const auto text = path.string();
  return text == home ? "~" : text.starts_with(home + "/") ? "~" + text.substr(home.size()) : text;
}

void Window::forgetVault(const std::string& root) {
  // Only the list and the saved tabs go; the folder and its notes stay where they are.
  std::erase(m_knownVaults, root);
  JsonParser* parser = json_parser_new();
  if (json_parser_load_from_file(parser, settingsFile().string().c_str(), nullptr)) {
    JsonNode* node = json_parser_get_root(parser);
    JsonObject* object = node && JSON_NODE_HOLDS_OBJECT(node) ? json_node_get_object(node) : nullptr;
    if (object && json_object_has_member(object, "sessions")) {
      json_object_remove_member(json_object_get_object_member(object, "sessions"), root.c_str());
      JsonGenerator* generator = json_generator_new();
      json_generator_set_pretty(generator, TRUE);
      json_generator_set_root(generator, node);
      gsize length = 0;
      gchar* text = json_generator_to_data(generator, &length);
      g_file_set_contents_full(settingsFile().string().c_str(), text, static_cast<gssize>(length),
                               G_FILE_SET_CONTENTS_CONSISTENT, 0600, nullptr);
      g_free(text);
      g_object_unref(generator);
    }
  }
  g_object_unref(parser);
  saveSettings();
}

void Window::chooseVault() {
  const auto unavailable = m_fileDialog.open(
      FileDialog::Kind::Folder, "Open Folder as Vault",
      [this, lifetime = std::weak_ptr<int>(m_lifetime)](const std::vector<std::string>& paths) {
        if (!lifetime.expired()) {
          openVault(paths.front());
        }
      });
  if (unavailable) {
    showNotice(*unavailable, true);
  }
}

void Window::loadSettings() {
  JsonParser* parser = json_parser_new();
  if (json_parser_load_from_file(parser, settingsFile().string().c_str(), nullptr)) {
    JsonNode* node = json_parser_get_root(parser);
    if (node && JSON_NODE_HOLDS_OBJECT(node)) {
      JsonObject* object = json_node_get_object(node);
      m_sidebarOpen = json_object_get_boolean_member_with_default(object, "sidebar", true);
      m_sidebarProgress = m_sidebarOpen ? 1.0F : 0.0F;
      m_editorFont = json_object_get_string_member_with_default(object, "editorFont", "");
      m_readingFont = json_object_get_string_member_with_default(object, "readingFont", "");
      m_editorSize = static_cast<float>(std::clamp<gint64>(
          json_object_get_int_member_with_default(object, "editorSize", 16), 10, 32));
      m_readingSize = static_cast<float>(std::clamp<gint64>(
          json_object_get_int_member_with_default(object, "readingSize", 16), 10, 32));
      m_readableLine = json_object_get_boolean_member_with_default(object, "readableLine", true);
      m_graphGrouped = json_object_get_boolean_member_with_default(object, "graphGroups", true);
      m_graphCloudsOn = json_object_get_boolean_member_with_default(object, "graphClouds", false);
      m_graphShade = json_object_get_boolean_member_with_default(object, "graphShade", true);
      m_graphTagsOn = json_object_get_boolean_member_with_default(object, "graphTags", true);
      m_graphSpacing = static_cast<float>(
          std::clamp(json_object_get_double_member_with_default(object, "graphSpacing", 1.0), 0.4, 3.0));
      m_graphGroupSpacing = static_cast<float>(
          std::clamp(json_object_get_double_member_with_default(object, "graphGroupSpacing", 0.3), 0.0, 1.0));
      m_graphZoom = static_cast<float>(
          std::clamp(json_object_get_double_member_with_default(object, "graphZoom", 1.0), 0.2, 4.0));
      m_graphPanX = static_cast<float>(json_object_get_double_member_with_default(object, "graphPanX", 0.0));
      m_graphPanY = static_cast<float>(json_object_get_double_member_with_default(object, "graphPanY", 0.0));
      sidebarWidth = static_cast<float>(json_object_get_int_member_with_default(object, "sidebarWidth", 240));
      rightWidth = static_cast<float>(json_object_get_int_member_with_default(object, "rightWidth", 270));
      m_rightOpen = json_object_get_boolean_member_with_default(object, "rightBar", false);
      m_rightProgress = m_rightOpen ? 1.0F : 0.0F;
      m_rightByCount = json_object_get_boolean_member_with_default(object, "rightByCount", false);
      m_rightPanel = static_cast<RightPanel>(
          std::clamp<gint64>(json_object_get_int_member_with_default(object, "rightPanel", 0), 0, 4));
      m_panel = static_cast<Panel>(std::clamp<gint64>(json_object_get_int_member_with_default(object, "panel", 0), 0, 2));
      if (json_object_has_member(object, "vaults")) {
        JsonArray* vaults = json_object_get_array_member(object, "vaults");
        for (guint i = 0; i < json_array_get_length(vaults); ++i) {
          m_knownVaults.emplace_back(json_array_get_string_element(vaults, i));
        }
      }
      if (json_object_has_member(object, "collapsed")) {
        JsonArray* collapsed = json_object_get_array_member(object, "collapsed");
        for (guint i = 0; i < json_array_get_length(collapsed); ++i) {
          m_collapsed.insert(json_array_get_string_element(collapsed, i));
        }
      }
    }
  }
  g_object_unref(parser);
}

void Window::saveSettings() const {
  if (!m_vault) {
    return;
  }
  // Keep the sessions of other vaults; replace this one's.
  JsonObject* sessions = json_object_new();
  JsonParser* parser = json_parser_new();
  if (json_parser_load_from_file(parser, settingsFile().string().c_str(), nullptr)) {
    JsonNode* node = json_parser_get_root(parser);
    JsonObject* object = node && JSON_NODE_HOLDS_OBJECT(node) ? json_node_get_object(node) : nullptr;
    if (object && json_object_has_member(object, "sessions")) {
      JsonObject* old = json_object_get_object_member(object, "sessions");
      GList* members = json_object_get_members(old);
      for (GList* it = members; it; it = it->next) {
        const char* name = static_cast<const char*>(it->data);
        json_object_set_member(sessions, name, json_node_copy(json_object_get_member(old, name)));
      }
      g_list_free(members);
    }
  }
  g_object_unref(parser);
  JsonObject* session = json_object_new();
  JsonArray* tabs = json_array_new();
  for (const auto& saved : m_tabs) {
    JsonObject* item = json_object_new();
    json_object_set_string_member(item, "path", saved.path.c_str());
    json_object_set_boolean_member(item, "reading", saved.mode == Mode::Read);
    json_array_add_object_element(tabs, item);
  }
  json_object_set_array_member(session, "tabs", tabs);
  json_object_set_int_member(session, "selected", static_cast<gint64>(m_selected));
  json_object_set_string_member(session, "cardsFolder", m_cardsFolder.c_str());
  json_object_set_string_member(session, "graphFolder", m_graphFolder.c_str());
  JsonObject* cardColors = json_object_new();
  for (const auto& [path, role] : m_cardColors) {
    json_object_set_string_member(cardColors, path.c_str(), cardColorName(role));
  }
  json_object_set_object_member(session, "cardColors", cardColors);
  JsonObject* cardLayouts = json_object_new();
  for (const auto& [path, layout] : m_cardLayouts) {
    JsonObject* item = json_object_new();
    json_object_set_int_member(item, "span", layout.span);
    json_object_set_int_member(item, "height", static_cast<gint64>(layout.height));
    json_object_set_object_member(cardLayouts, path.c_str(), item);
  }
  json_object_set_object_member(session, "cardLayouts", cardLayouts);
  JsonArray* cardOrder = json_array_new();
  for (const auto& path : m_cardOrder) {
    json_array_add_string_element(cardOrder, path.c_str());
  }
  json_object_set_array_member(session, "cardOrder", cardOrder);
  json_object_set_boolean_member(session, "noteReading", m_noteMode == Mode::Read);
  json_object_set_object_member(sessions, m_vault->root().string().c_str(), session);

  JsonObject* object = json_object_new();
  json_object_set_boolean_member(object, "sidebar", m_sidebarOpen);
  json_object_set_int_member(object, "panel", static_cast<gint64>(m_panel));
  json_object_set_string_member(object, "editorFont", m_editorFont.c_str());
  json_object_set_int_member(object, "editorSize", static_cast<gint64>(m_editorSize));
  json_object_set_string_member(object, "readingFont", m_readingFont.c_str());
  json_object_set_int_member(object, "readingSize", static_cast<gint64>(m_readingSize));
  json_object_set_boolean_member(object, "readableLine", m_readableLine);
  json_object_set_boolean_member(object, "graphGroups", m_graphGrouped);
  json_object_set_boolean_member(object, "graphClouds", m_graphCloudsOn);
  json_object_set_boolean_member(object, "graphShade", m_graphShade);
  json_object_set_boolean_member(object, "graphTags", m_graphTagsOn);
  json_object_set_double_member(object, "graphSpacing", m_graphSpacing);
  json_object_set_double_member(object, "graphGroupSpacing", m_graphGroupSpacing);
  json_object_set_double_member(object, "graphZoom", m_graphZoom);
  json_object_set_double_member(object, "graphPanX", m_graphPanX);
  json_object_set_double_member(object, "graphPanY", m_graphPanY);
  json_object_set_int_member(object, "sidebarWidth", static_cast<gint64>(sidebarWidth));
  json_object_set_int_member(object, "rightWidth", static_cast<gint64>(rightWidth));
  json_object_set_boolean_member(object, "rightBar", m_rightOpen);
  json_object_set_boolean_member(object, "rightByCount", m_rightByCount);
  json_object_set_int_member(object, "rightPanel", static_cast<gint64>(m_rightPanel));
  JsonArray* vaults = json_array_new();
  for (const auto& vault : m_knownVaults) {
    json_array_add_string_element(vaults, vault.c_str());
  }
  json_object_set_array_member(object, "vaults", vaults);
  JsonArray* collapsed = json_array_new();
  for (const auto& folder : m_collapsed) {
    json_array_add_string_element(collapsed, folder.c_str());
  }
  json_object_set_array_member(object, "collapsed", collapsed);
  json_object_set_object_member(object, "sessions", sessions);
  JsonNode* root = json_node_new(JSON_NODE_OBJECT);
  json_node_take_object(root, object);
  JsonGenerator* generator = json_generator_new();
  json_generator_set_pretty(generator, TRUE);
  json_generator_set_root(generator, root);
  gsize length = 0;
  gchar* text = json_generator_to_data(generator, &length);
  g_mkdir_with_parents(settingsFile().parent_path().string().c_str(), 0700);
  g_file_set_contents_full(settingsFile().string().c_str(), text, static_cast<gssize>(length), G_FILE_SET_CONTENTS_CONSISTENT,
                           0600, nullptr);
  g_free(text);
  g_object_unref(generator);
  json_node_unref(root);
}

void Window::pollChanges() {
  if (!m_vault) {
    return;
  }
  const auto fingerprint = m_vault->fingerprint();
  if (fingerprint == m_fingerprint) {
    return;
  }
  m_fingerprint = fingerprint;
  m_vault->scan();
  refreshTree();
  refreshBookmarks();
  // Reload notes changed elsewhere; an unsaved edit here wins and is saved over it.
  for (auto it = m_notes.begin(); it != m_notes.end();) {
    auto& [path, state] = *it;
    if (!m_vault->exists(path)) {
      it = m_notes.erase(it);
      continue;
    }
    const auto modified = m_vault->modified(path);
    if (modified != state.modified && !state.dirty) {
      try {
        state.text = m_vault->read(path);
        state.modified = modified;
      } catch (const std::exception&) {
      }
      if (path == m_shownPath) {
        m_shownPath.clear(); // force showCurrent to load it again
      }
    }
    ++it;
  }
  for (auto& open : m_tabs) {
    if (!open.path.empty() && !specialTab(open.path) && !m_vault->exists(open.path)) {
      open.path.clear(); // deleted elsewhere
    }
  }
  rebuildTabs();
  showCurrent();
  refreshRight();
}

void Window::showNotice(std::string text, bool error) {
  m_noticeText->setText(text);
  m_noticeText->setColor(colorSpecFromRole(error ? ColorRole::Error : ColorRole::OnSurface));
  m_notice->setVisible(true);
  m_noticeTimer.start(std::chrono::seconds(error ? 6 : 3), [this] {
    m_notice->setVisible(false);
    m_surface.requestLayout();
  });
  m_surface.requestLayout();
}

} // namespace carnet
