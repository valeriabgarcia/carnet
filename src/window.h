#pragma once

#include "core/timer_manager.h"
#include "attachments.h"
#include "file_dialog.h"
#include "find.h"
#include "markdown.h"
#include "reader_selection.h"
#include "table.h"
#include "render/animation/animation_manager.h"
#include "render/scene/input_dispatcher.h"
#include "ui/palette.h"
#include "vault.h"
#include "wayland/toplevel_surface.h"

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

class Box;
class Button;
class ContextMenuControl;
class Flex;
class Glyph;
class Image;
class Input;
class InputArea;
class Label;
class ManualBox;
class Node;
class RenderContext;
class Slider;
class Toggle;
class Renderer;
class ScrollView;
class TextInputService;
struct KeyboardEvent;
struct PointerEvent;

namespace carnet {

class TableView;
class Clipboard;
struct Picture;

// "~/Cloud" for a folder in the home directory.
std::string tildePath(const std::filesystem::path& path);
// Quiet list rows like Obsidian's: no fill until hovered, a soft grey when selected.
void styleRow(Button& button, bool selected);
// Counts each #tag (body, outside code) and frontmatter tag of a note once.
void collectTags(std::string_view text, std::map<std::string, int>& counts);
// Card colours as saved in the settings: "primary", "secondary" or "tertiary".
std::optional<ColorRole> cardColorFromName(std::string_view name);
const char* cardColorName(ColorRole role);
// A card's size in Cards View, set by dragging its corner: columns it spans, and a height in
// pixels (0: as tall as its text).
struct CardLayout {
  int span = 1;
  float height = 0.0F;
};
// A sidebar list row; `rightClick` gets the pointer position.
std::unique_ptr<Button> listRow(std::string text, const char* glyph, float indent, bool selected,
                                std::function<void()> click, std::function<void(float, float)> rightClick = nullptr);
// The tab path that shows the graph instead of a note.
inline constexpr const char* graphTab = "::graph";
// The tab path that shows every note as a card, like Google Keep.
inline constexpr const char* cardsTab = "::cards";
// Tabs that show a view of the vault rather than one note.
inline bool specialTab(const std::string& path) { return path == graphTab || path == cardsTab; }

// The Obsidian-style window: icon ribbon, sidebar (files, search, bookmarks) with the vault
// switcher, note tabs in the header, and each note in an editing or reading view.
class Window {
public:
  Window(WaylandConnection& connection, RenderContext& renderer, TextInputService& textInput, std::string vault);
  ~Window();
  Window(const Window&) = delete;
  Window& operator=(const Window&) = delete;

  bool running() const noexcept { return m_surface.isRunning(); }

private:
  static constexpr float headerHeight = 46.0F;
  static constexpr float ribbonWidth = 46.0F;

  static constexpr float navHeight = 40.0F;
  static constexpr float statusHeight = 28.0F;
  static constexpr float findHeight = 40.0F;
  static constexpr float readableWidth = 760.0F;


  enum class Panel { Files, Search, Bookmarks };
  enum class Mode { Edit, Read };
  enum class Dialog { None, Switcher, Commands, NewNote, Rename, NewFolder, Delete, Shortcuts, Settings, FontPicker, Vaults };
  enum class Menu { None, Note, Tree, Vault, Tabs, Editor, Folders, Reader };
  enum class RightPanel { Backlinks, Outgoing, Tags, Properties, Outline };
  struct GraphNode {
    std::string path;
    float x = 0.0F, y = 0.0F, vx = 0.0F, vy = 0.0F;
    int degree = 0;
    int group = 0;     // index into m_graphGroups; -1 for a tag
    bool tag = false;  // a #tag rather than a note: `path` holds the tag's name
    Box* dot = nullptr;
    Label* label = nullptr;
  };

  struct Tab {
    std::string path; // empty: the new tab page
    Mode mode = Mode::Edit;
    std::vector<std::string> back;
    std::vector<std::string> forward;
    std::pair<float, float> scroll{};
  };
  struct Note {
    std::string text;
    std::int64_t modified = 0;
    bool dirty = false;
  };
  struct Command {
    std::string label;
    std::string glyph;
    std::string shortcut;
    std::function<void()> run;
  };

  // window.cpp
  void buildScene();
  void buildHeader();
  void buildMain();
  void prepareFrame();
  void pointer(const PointerEvent& event);
  void key(const KeyboardEvent& event);
  bool shortcut(const KeyboardEvent& event);
  void openVault(const std::filesystem::path& root);
  void forgetVault(const std::string& root);
  void chooseVault();
  void loadSettings();
  void saveSettings() const;
  void pollChanges();
  void showNotice(std::string text, bool error = false);
  void setSidebar(bool open);
  md::Colors colors() const;
  void applyFonts();
  void fadeIn(Node& node);

  // window_sidebar.cpp
  void buildSidebar();
  void setPanel(Panel panel);
  void refreshTree();
  void refreshSearch();
  void refreshBookmarks();
  void openMenu(Menu menu, std::string path, float x, float y);
  void closeMenu();
  // The folder filter of the graph and Cards View ("" shows the whole vault), kept per vault.
  void setViewFolder(bool graph, std::string folder);
  void checkViewFolders();
  // Dragging tree rows onto folders moves them there.
  void wireDrag(Button& row, const std::string& path);
  void updateDrop();
  void finishDrag();
  void moveItem(const std::string& from, const std::string& folder);
  // After a rename or move: tabs, cached notes, bookmarks, folds and filters follow the new path.
  void moved(const std::string& from, const std::string& to);

  // window_panels.cpp: the right sidebar
  void buildRightBar();
  void setRightBar(bool open);
  void setRightPanel(RightPanel panel);
  void refreshRight();
  void goToLine(int line);

  // window_format.cpp: the editor's right-click menu
  void openEditorMenu(float x, float y);
  void openSubmenu(int id, float rowY);
  void format(int id);
  void wrapSelection(std::string_view open, std::string_view close);
  void setLinePrefix(int kind);
  void insertSnippet(std::string_view before, std::string_view after = {});
  void editorKey(std::uint32_t sym);

  // window_graph.cpp
  void buildGraph();
  void openGraph();
  void rebuildGraph();
  void stepGraph();
  ColorSpec graphGroupColor(int group, float alpha) const;
  void layoutGraph(Renderer& renderer, float x, float y, float width, float height);
  int graphNodeAt(float localX, float localY) const;

  // window_cards.cpp
  void buildCards();
  void openCards();
  void rebuildCards();
  void layoutCards(Renderer& renderer, float x, float y, float width, float height);
  // Places the cards: each goes, in order, where the columns it spans are lowest.
  void packCards(Renderer& renderer);
  // Card drag: a press on a card, then moving reorders it; a press on its corner resizes it.
  void cardPressed(const std::string& path, bool corner);
  void cardMotion();
  void cardReleased();
  void saveCardOrder();

  // window_notes.cpp
  void newTab(std::string path = {});
  // Selects the tab already showing `path`, if there is one: a note or view is open only once.
  bool selectOpenTab(const std::string& path);
  void selectTab(std::size_t index);
  void closeTab(std::size_t index);
  void rebuildTabs();
  void open(const std::string& path, bool inNewTab = false);
  void openLink(const md::Run& run);
  void goBack(bool forward);
  // remember: a choice the user made (Ctrl+E, the mode button), kept for notes opened from views.
  void setMode(Mode mode, bool remember = true);
  void showCurrent();
  void setupReaderInput();
  void readerClicked(float sceneY);
  void rebuildReader();
  // The reading view shows and no text field has the keyboard, so Ctrl+C and Ctrl+A are its own.
  bool readerFocused();
  // The current tab's file read as a table (.tsv, .csv), or nothing for a note.
  std::optional<table::Format> tableFormat();
  bool tableFocused();
  // The status bar text for the current tab's text: counts for a note, its shape for a table.
  std::string statusText(const std::string& text);
  bool copySelection();
  void addBlock(Flex& parent, const md::Block& block);
  void addRuns(Flex& parent, const std::vector<md::Run>& runs, float fontSize, bool bold, ColorRole color);
  void addImage(Flex& parent, const md::Run& run);
  // Sizes the reading view's pictures to their own size or the column, and the block being
  // edited in place to its text. Called from layout.
  void fitReader(float column);
  // Reading view, edited in place like Obsidian's Live Preview: a click on a block turns it into
  // its Markdown, which goes back into the note as it is typed.
  void editBlock(std::size_t index, std::optional<std::size_t> caret = std::nullopt);
  void editNewBlock(); // a new paragraph at the end of the note
  void insertInlineEditor(Flex& parent, Node* replaced, const std::string& source, std::optional<std::size_t> caret);
  void inlineChanged(const std::string& text);
  // Shows the block rendered again; returns how many lines the edit added (or took away).
  std::ptrdiff_t finishInlineEdit();
  // Closes the editor without a rebuild, when the view goes to another note or mode.
  void dropInlineEdit();
  // Pictures, kept like Obsidian's attachments: pasted, dropped or picked files go in the vault's
  // attachment folder and are embedded where the caret is.
  bool pastePicture();
  void insertPictures(const Picture& picture, std::optional<std::size_t> afterBlock = std::nullopt);
  void insertEmbeds(const std::string& embeds, std::optional<std::size_t> afterBlock);
  void chooseImage(std::optional<std::size_t> afterBlock = std::nullopt);
  void pictureDropped(Picture picture, float x, float y);
  void updateStatus();
  void edited(const std::string& text);
  void saveNow();
  Note& note(const std::string& path);
  void newNote(std::string folder = {});
  Tab& tab() { return m_tabs[m_selected]; }

  // window_find.cpp: Find in the open note, in either view, or in a table
  void buildFind();
  void setFind(bool open);
  // Searches again; `select` also goes to the nearest match, otherwise the view stays put.
  void updateFind(bool select);
  void findNext(int delta);
  void showFound();
  bool findKey(const KeyboardEvent& event);

  // window_dialogs.cpp
  void buildDialogs();
  void openDialog(Dialog dialog, std::string path = {});
  void closeDialog();
  void filterDialog();
  void moveHighlight(int delta);
  void showRowWindow();
  void activate(std::size_t index);
  void confirmDialog();
  std::vector<Command> commands();

  WaylandConnection& m_connection;
  RenderContext& m_renderer;
  AnimationManager m_animations;
  std::unique_ptr<Box> m_root;
  ToplevelSurface m_surface;
  InputDispatcher m_input;
  std::shared_ptr<int> m_lifetime = std::make_shared<int>(0);
  FileDialog m_fileDialog;
#ifdef _WIN32
  void colorCaption();
  Signal<>::ScopedConnection m_captionPalette;
#endif

  std::unique_ptr<Vault> m_vault;
  std::vector<std::string> m_knownVaults; // opened in Carnet, besides Obsidian's list
  std::uint64_t m_fingerprint = 0;
  std::map<std::string, Note> m_notes;
  std::vector<Tab> m_tabs;
  std::size_t m_selected = 0;
  Mode m_noteMode = Mode::Edit; // the mode last chosen by the user, for notes opened from views
  std::string m_shownPath; // what the editor currently holds
  bool m_loading = false;  // setValue in progress: not a user edit
  std::set<std::string> m_collapsed;
  Panel m_panel = Panel::Files;
  bool m_sidebarOpen = true;
  float m_sidebarProgress = 1.0F; // animated width share of the sidebar
  float sidebarWidth = 240.0F;  // both sidebars: drag their inner edge to resize, like Luciole's Places
  float rightWidth = 270.0F;
  InputArea* m_resizeHandles[2] = {}; // left, right
  Box* m_resizeLines[2] = {};
  int m_resizing = -1;
  float m_resizePressX = 0.0F;
  float m_resizeStartWidth = 0.0F;
  void buildResizeHandles();
  void resizeSidebar(int side, float width);
  float m_pointerX = 0.0F;
  float m_pointerY = 0.0F;
  // Settings
  std::string m_editorFont;  // empty: the system font
  std::string m_readingFont;
  float m_editorSize = 16.0F;
  float m_readingSize = 16.0F;
  bool m_readableLine = true;
  bool m_pickingEditorFont = true;
  Timer m_saveTimer;
  Timer m_pollTimer;
  Timer m_searchTimer;
  Timer m_noticeTimer;
  // Right sidebar
  bool m_rightOpen = false;
  float m_rightProgress = 0.0F;
  RightPanel m_rightPanel = RightPanel::Backlinks;
  Box* m_rightBar = nullptr;
  Box* m_rightDivider = nullptr;
  ScrollView* m_rightList = nullptr;
  Button* m_rightToggle = nullptr;
  Button* m_rightButtons[5] = {};
  Button* m_tabsMenuButton = nullptr;
  Flex* m_rightTools = nullptr;   // sort and filter, for the tags and properties panels
  Input* m_rightFilter = nullptr;
  Button* m_rightSort = nullptr;
  bool m_rightAllNotes = false; // the graph or Cards View lists every note while none is hovered
  bool m_rightByCount = false;
  float m_tabWidth = 176.0F;      // widest a tab may be; shrinks as tabs are added
  Box* m_subFrame = nullptr;      // a submenu beside the menu
  ContextMenuControl* m_subMenu = nullptr;
  float m_subRowY = 0.0F;
  float m_menuFrameX = 0.0F;
  float m_menuFrameY = 0.0F;
  std::vector<std::pair<int, Node*>> m_headings; // reading view: source line -> heading node
  // Reading view blocks, for copying: the node and its Markdown source.
  struct ReaderBlock {
    Node* node = nullptr;
    std::string source;
    std::size_t first = 0; // its source lines: [first, last)
    std::size_t last = 0;
  };
  std::vector<ReaderBlock> m_readerBlocks;
  struct ReaderImage {
    Image* image = nullptr;
    int width = 0; // asked for in the note ("|300"), 0: the picture's own
    int height = 0;
  };
  std::vector<ReaderImage> m_readerImages;
  float m_readerColumn = readableWidth;
  std::string m_readerPath; // the note the reading view shows, to keep its scroll on a rebuild
  std::optional<float> m_readerScroll; // put back once the rebuilt view is laid out
  // The block being edited in place: an editor over its lines [first, first + count).
  struct InlineEdit {
    Input* input = nullptr;
    std::string path;
    std::size_t first = 0;
    std::size_t count = 0;
    std::size_t original = 0; // its line count before the edit
    bool fresh = false; // a new paragraph at the end, not yet separated from the one before
  };
  std::optional<InlineEdit> m_inline;
  int m_inlineGeneration = 0;
  Clipboard* m_clipboard = nullptr;
  ReaderSelection m_selection;
  bool m_readerDragging = false;
  int m_readerMenuBlock = -1;
  std::size_t m_backlinkCount = 0;
  // Cards
  Box* m_cardsLayer = nullptr;
  Input* m_cardsFilter = nullptr;
  ScrollView* m_cardsScroll = nullptr;
  struct Card {
    std::string path;
    bool pinned = false; // bookmarked: shown in the first section
    Flex* box = nullptr;
    InputArea* area = nullptr; // makes the whole card clickable
    InputArea* corner = nullptr; // drag to resize
    float x = 0.0F, y = 0.0F, w = 0.0F, h = 0.0F; // its slot on the board
    float measuredW = -1.0F, measuredH = 0.0F;      // its text's height at a width, kept between packs
  };
  std::vector<Card> m_cards;      // in display order
  ManualBox* m_cardBoard = nullptr; // the scrolled area the cards are placed on
  Label* m_cardTitles[2] = {};      // "Bookmarked" and "Others", when both have cards
  Box* m_cardSlot = nullptr;        // marks where the dragged card will land
  Label* m_cardsEmpty = nullptr;
  bool m_cardsPacked = false;
  float m_cardColumnWidth = 1.0F;
  int m_cardColumns = 0;
  int m_cardDrag = -1;        // the pressed card
  bool m_cardResizing = false; // pressed on its corner
  bool m_cardMoved = false;    // moved far enough to be a drag, not a click
  float m_cardPressX = 0.0F;
  float m_cardPressY = 0.0F;
  float m_cardGrabX = 0.0F;    // moving: where the card was grabbed, from its top left;
  float m_cardGrabY = 0.0F;    // resizing: its size when the drag started
  std::string m_cardOver;      // the card last swapped with, so it is not swapped back at once
  Timer m_cardsTimer;
  std::string m_cardsFolder;
  // Card colors by note path: a palette accent role (Primary, Secondary or Tertiary).
  std::map<std::string, ColorRole> m_cardColors;
  std::map<std::string, CardLayout> m_cardLayouts;
  std::vector<std::string> m_cardOrder; // set by dragging; notes not in it come first, newest first
  Button* m_cardsFolderButton = nullptr;
  std::string m_graphFolder;
  Button* m_graphFolderButton = nullptr;
  // Tree drag and drop
  struct TreeRow {
    Button* button = nullptr;
    std::string path;
    std::string target; // the folder a drop on this row moves into
    bool folder = false;
  };
  std::vector<TreeRow> m_treeRows;
  std::string m_dragPath; // pressed row, until released
  bool m_dragging = false;
  bool m_dragSuppress = false; // the click that ends a drag does nothing
  float m_dragStartX = 0.0F;
  float m_dragStartY = 0.0F;
  std::optional<std::string> m_dropTarget;
  Flex* m_dragGhost = nullptr;
  Label* m_dragLabel = nullptr;
  // Graph
  Box* m_graphLayer = nullptr;
  InputArea* m_graphInput = nullptr;
  std::vector<GraphNode> m_graphNodes;
  std::vector<std::pair<int, int>> m_graphEdges;
  std::vector<Box*> m_graphEdgeBoxes;
  Timer m_graphTimer;
  // The note hovered in the graph or Cards View: the right sidebar describes it.
  std::string m_peekPath;
  Timer m_peekTimer;
  int m_graphSteps = 0;
  int m_graphMaxDegree = 0;
  // Groups are the top-level folders of the shown folder; "" holds the notes directly in it.
  std::vector<std::string> m_graphGroups;
  std::vector<Image*> m_graphClouds; // drawn with Cairo, since the scene has no free shapes
  std::vector<std::pair<Box*, Label*>> m_graphLegend;
  std::vector<Label*> m_graphCloudLabels;
  Button* m_graphDisplayButton = nullptr;
  Flex* m_graphPanel = nullptr; // the Display panel: toggles and spacing sliders
  bool m_graphGrouped = true;
  bool m_graphCloudsOn = false;
  bool m_graphShade = true;
  bool m_graphTagsOn = true; // tags as nodes, linked to the notes that use them
  float m_graphSpacing = 1.0F;      // scales how hard notes push apart
  float m_graphGroupSpacing = 0.3F; // extra push between notes of different folders
  void resettleGraph();
  void syncGraphPanel();
  std::vector<std::pair<Toggle*, bool*>> m_graphToggles;
  std::vector<std::pair<Slider*, float*>> m_graphSliders;
  bool m_graphSyncing = false; // true while the panel's controls are set from the saved values
  Timer m_graphSaveTimer; // saves zoom and pan once the view stops moving
  void peek(std::string path);
  float m_graphZoom = 1.0F;
  float m_graphPanX = 0.0F;
  float m_graphPanY = 0.0F;
  int m_graphHover = -1;
  int m_graphHeld = -1;       // the node pressed and held: it stays lit and follows the pointer
  int m_graphLit = -1;        // the node whose links are lit (kept while the light fades out)
  float m_graphFade = 0.0F;   // 0: every node alike, 1: all but the lit node and its neighbours dimmed
  Timer m_graphFadeTimer;
  void focusGraph();
  bool m_graphDragging = false;
  bool m_graphMoved = false;
  float m_graphDragX = 0.0F;
  float m_graphDragY = 0.0F;
  float m_graphPressX = 0.0F; // where the drag started, to tell a click from a drag
  float m_graphPressY = 0.0F;
  std::uint32_t m_graphButton = 0; // the button of the drag in progress
  float m_graphW = 1.0F;
  float m_graphH = 1.0F;

  // Header
  Box* m_header = nullptr;
  Button* m_sidebarButton = nullptr;
  Button* m_panelButtons[3] = {};
  Flex* m_tabStrip = nullptr;
  Button* m_newTabButton = nullptr;
  // Ribbon
  Flex* m_ribbon = nullptr;
  // Sidebar
  Box* m_sidebar = nullptr;
  ScrollView* m_tree = nullptr;
  Input* m_searchInput = nullptr;
  ScrollView* m_searchResults = nullptr;
  ScrollView* m_bookmarkList = nullptr;
  Button* m_vaultButton = nullptr;
  Button* m_helpButton = nullptr;
  Box* m_divider = nullptr;
  // Main
  Box* m_pane = nullptr;      // the rounded surface the notes sit on
  Box* m_statusBox = nullptr;
  Flex* m_nav = nullptr;
  Button* m_backButton = nullptr;
  Button* m_forwardButton = nullptr;
  Label* m_breadcrumb = nullptr;
  Button* m_findButton = nullptr;
  Button* m_modeButton = nullptr;
  Box* m_editorLayer = nullptr;
  Input* m_editor = nullptr;
  ScrollView* m_reader = nullptr;
  TableView* m_table = nullptr;
  // Find
  Flex* m_findBar = nullptr;
  Input* m_findQuery = nullptr;
  Label* m_findCount = nullptr;
  Button* m_findCaseButton = nullptr;
  bool m_findOpen = false; // stays open from note to note; hidden in the graph and Cards View
  bool m_findCase = false;
  std::vector<Match> m_findMatches;   // editing view
  std::vector<std::size_t> m_findRows; // table view
  std::size_t m_findTotal = 0;
  std::optional<std::size_t> m_findIndex; // the current match
  float m_findFrom = 0.0F; // reading view: where the last match was, in the scene
  bool m_findPending = false; // the reading view was rebuilt: search it once it is laid out
  bool m_findSelect = false;  // and go to the nearest match
  Flex* m_welcome = nullptr;
  Label* m_status = nullptr;
  Flex* m_notice = nullptr;
  Label* m_noticeText = nullptr;
  // Menus
  InputArea* m_menuDismiss = nullptr;
  Box* m_menuFrame = nullptr;
  ContextMenuControl* m_menu = nullptr;
  Menu m_menuKind = Menu::None;
  std::string m_menuPath;
  float m_menuX = 0.0F;
  float m_menuY = 0.0F;
  // Dialogs
  Box* m_shade = nullptr;
  Flex* m_dialog = nullptr;
  Label* m_dialogTitle = nullptr;
  Label* m_dialogText = nullptr;
  Input* m_dialogInput = nullptr;
  Flex* m_dialogList = nullptr;
  Flex* m_dialogActions = nullptr;
  Button* m_dialogConfirm = nullptr;
  Dialog m_dialogKind = Dialog::None;
  std::string m_dialogPath;
  std::vector<std::function<void()>> m_choices; // actions of the listed rows
  std::vector<Button*> m_choiceButtons;
  std::vector<Node*> m_choiceRows;   // all rows; only a window of them shows
  std::size_t m_rowOffset = 0;
  std::size_t m_visibleRows = 12;    // as many as fit the window height
  std::size_t m_highlight = 0;
};

} // namespace carnet
