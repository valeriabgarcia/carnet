# Carnet

> This is a copy of [CommanderSouza/carnet](https://github.com/CommanderSouza/carnet), the original project, with
> native Windows support added. See [Windows](#windows) to build it there; on Linux it works as before.

Carnet is a native Wayland notes app for the Noctalia desktop, laid out like Obsidian and
working on the same vaults. A *carnet* is a notebook. The icon is a gold notebook with a ribbon
bookmark on an indigo disc, alongside Lucarne, Lueur, Veilleuse, Rossignol, Clarté, Sillage,
Gigogne and Luciole.

![Carnet](docs/screenshot.png)

It uses the pinned Noctalia UI toolkit from Luciole (with Lucarne's editor patches), without
GTK or Qt. It appears as **Notes** in launchers; its app ID is `local.carnet.Notes`.

## Obsidian compatibility

A vault is a plain folder of Markdown files, and Carnet keeps it exactly as Obsidian does, so
the same vault works in Obsidian on a phone and in Carnet here:

- Notes are `.md` files saved as typed, frontmatter included. Nothing is converted.
- `[[Wikilinks]]`, `[[Note|alias]]`, `[[Note#Heading]]` and `![[embeds]]` resolve like
  Obsidian's (exact path first, then by note name, then other files by their full name, as in
  `[[games.tsv]]`). Following a link to a missing note
  creates it.
- Pictures are attachments, as in Obsidian: a pasted, dropped or picked picture is saved in the
  vault's attachment folder and embedded where the caret is. By default that folder is `Images`
  at the top of the vault (made the first time a picture is added), not the vault's top level.
  Carnet follows the vault's own Obsidian settings in `.obsidian/app.json` when they are set:
  `attachmentFolderPath` (Default location for new attachments: `/` the vault's top level, `name`
  a vault folder, `./` the note's folder, `./name` a folder beside the note), Use `[[Wikilinks]]`
  and New link format. Pasting gives `![[Pasted image 20261221093015.png]]` (found by name, so it
  works from any note) with the default link settings, and
  `![](attachments/Pasted%20image%2020261221093015.png)` in a vault set to `./attachments` and
  Markdown links with relative paths. To make Obsidian use the same folder, set its Default
  location for new attachments to "In the folder specified below" and `Images`. Both forms show the picture in reading view, with Obsidian's sizes
  (`![[photo.png|300]]`, `![[photo.png|300x200]]`, `![alt|300](photo.png)`). Pictures on the web
  are not fetched; their address shows as a link.
- Bookmarks are read from and written to `.obsidian/bookmarks.json`, groups included.
- Deleted notes go to the vault's `.trash` folder, as with Obsidian's own trash.
- Carnet's own state (open tabs, sidebar) lives in `~/.local/state/carnet/settings.json`
  (`%LOCALAPPDATA%\carnet\settings.json` on Windows), never inside the vault.

## The window

- **Ribbon** (far left): new note, new folder, collapse all; then quick switcher, graph view, cards, command palette; Settings at the bottom.
- **Sidebar**: Files, Search and Bookmarks, chosen at its top; the vault switcher at the bottom
  left lists your vaults with where they live, opens any folder as a vault, and **Manage
  vaults…** removes vaults from the list (their files stay). Drag a note, file or folder onto a
  folder in the tree to move it there, or onto empty space to move it to the top level.
- **Tabs** in the header, one note each, with back and forward history; opening a note that
  already has a tab switches to that tab; the menu at their right
  end lists open tabs, closes them all or bookmarks them. Middle-click a tab to close it.
- **Right sidebar** (toggle at the top right): backlinks and unlinked mentions, outgoing links,
  the note's tags and properties (the whole vault's when no note is open), and the note's outline
  (click a heading to jump to it).
- **Graph view** (ribbon or command palette): every note and the links between them. Drag to
  pan, scroll to zoom, click to open a note. Hovering a note, or holding it with the right button, lights it,
  its links and its neighbours and dims everything else; drag with the right button to move a note. The **Display** panel has four switches and two sliders:
  **Group by folder** gives each top-level folder its own colour (hues spread from the palette's
  tertiary), pulls its notes together and lists the folders top right; **Folder clouds** draws a
  light rounded shape in the folder's colour around each group, with its name above; **Shade by links** makes notes with more
  links stronger; **Show tags** adds each tag as a small diamond linked to the notes that use it
  (click one to search for it); **Spacing** spreads all notes apart and **Group spacing** pushes the folders
  apart from each other. The options, zoom and position are remembered. The hovered and open notes are primary. With the right sidebar open, hovering a note shows its backlinks,
  links, outline, tags and properties there; with no note hovered it lists every note in view, and its filter finds notes by name or text (with the matching line); Tags and Properties then cover the whole vault. The folder button at
  the top left shows only one folder's notes.

  ![Graph view](docs/graph.png)

- **Edit / Reading** toggle (Ctrl+E): the editor shows the Markdown with colours; reading view
  renders headings, lists, clickable tasks, callouts, quotes, tables, code, properties, pictures
  and links.
- **Reading view is editable**, like Obsidian's Live Preview but a block at a time: click a
  paragraph, heading, list item, table or picture and it turns into its Markdown, where you type;
  the rest of the note stays rendered. Esc, or a click on another block, shows it rendered again.
  A click below the last block starts a new paragraph. Changes save as you type, as in the
  editor. Drag to select text and copy it with Ctrl+C; Ctrl+A selects the whole note.
  Right-click for Copy, the block's Markdown, the whole note, Edit block or Insert picture.
- **Pictures**: paste a copied picture or image file with Ctrl+V, drop image files on the note,
  or pick them with Insert → Picture… (right-click in the editor), Insert picture… (right-click
  in reading view) or the command palette. PNG, JPEG, GIF and BMP always show; WebP, SVG and
  AVIF show where their gdk-pixbuf loaders are installed.
- **Tables**: `.tsv` and `.csv` files in the vault open in Carnet too. Reading view shows them
  as a table whose header row stays at the top while the rows scroll; only the rows on screen
  are drawn, so files with thousands of rows stay smooth. Click a row or use the arrows,
  Home and End to select one, and Ctrl+C copies it in the file's own format. CSV follows RFC
  4180 (quoted fields may hold commas, quotes and line breaks). Edit mode shows the plain text,
  and the status bar counts rows and columns. Tables are dots in the graph view, linked to the
  notes that mention them (`[[games.tsv]]`). The parser and table view are shared with Lucarne.
- **Find in note** (Ctrl+F, or the magnifier beside the Edit / Reading toggle): a bar over the note
  with the number of matches, Match case and the arrows to the previous and next one. The editor
  finds in the Markdown; the reading view finds in the text as it reads, also across links and
  bold words, and marks every match; a table selects the rows that hold one. It starts with the
  words selected in the note and stays open while you change notes or views.
- **Cards View** (ribbon or command palette): every note as a card with its title and first lines,
  like Google Keep, in as many columns as fit. Bookmarked notes sit in their own section on
  top, the rest follow from the most recently changed until you drag a card to another place,
  which keeps that order (per vault). A folder button and a text filter at the
  top; click a card to open it, right-click for the note menu, where **Card color** gives a card the
  palette's primary, secondary or tertiary colour (kept per vault). Drag a card's bottom-right corner to resize it: the width snaps to whole columns and the height is free; the other cards pack around it, and **Reset card size** in the menu fits it to its text again. Hovering a card with the right
  sidebar open shows that note's backlinks, links, outline, tags and properties, and with no card hovered the sidebar lists every note, as in the graph. Both views remember their folder
  for each vault.

  ![Cards View](docs/cards.png)

- **Right-click in the editor**: add a link or an external link; Format (bold, italic,
  strikethrough, highlight, code, math, comment, clear); Paragraph (bullet, numbered and task
  lists, headings 1–6, body, quote); Insert (picture, footnote, table, callout, rule, code and
  math blocks); cut, copy, paste and select all. Formats toggle: applying one twice removes it.
- **Status bar**: backlinks, words and characters (rows and columns for a table).
- **Settings** (the gear at the bottom of the ribbon): font and size for the editing view and
  for the reading view, and readable line length.
- Notes save by themselves shortly after typing stops. Changes made by other apps (Obsidian,
  a sync client) are picked up within two seconds.

| Shortcut | Action |
| --- | --- |
| `Ctrl+N` / `Ctrl+O` / `Ctrl+P` | New note / quick switcher / command palette |
| `Ctrl+E` | Toggle reading view |
| `Ctrl+C` / `Ctrl+A` | Reading view: copy the selection / select all |
| Click / `Esc` | Reading view: edit a block in place / show it rendered again |
| `Ctrl+V` | Paste a copied picture or image file as an attachment (text pastes as text) |
| Arrows, `Home` / `End`, `Ctrl+C` | Table view: select a row, copy it |
| `Ctrl+F`, then `Enter` or `F3` / `Shift+Enter` or `Shift+F3` | Find in the open note, next / previous match |
| `Esc` | Close Find |
| `Ctrl+Shift+F` | Search all notes |
| `Ctrl+G` / `Ctrl+Shift+C` | Graph view / Cards View |
| `Ctrl+T` / `Ctrl+W` / `Ctrl+Tab` | New / close / next tab |
| `Alt+←` / `Alt+→` | Back / forward |
| `F1` / `F10` / `F11` | Shortcuts / command palette / fullscreen |

## Sync

Carnet does not sync by itself: keep the vault in a folder that
[Navette](https://git.disroot.org/souzaricardo/navette) syncs with your WebDAV server
(Nextcloud and others). Carnet picks up files that change on disk within two seconds.

## CLI

The same `carnet` binary runs these commands without opening a window:

```sh
carnet capture [--vault PATH] [--note NAME] TEXT
carnet search [--vault PATH] QUERY
carnet backlinks [--vault PATH] NOTE
carnet check-links [--vault PATH]
```

Without `--vault`, commands use the most recently opened vault from Carnet's settings;
they fail if there is none. `capture` appends a `- [YYYY-MM-DD HH:MM] TEXT` line
to `Quick Notes.md` by default (or to the named note, creating it if needed).
`search` matches text or `#tags` and prints `path:line: text`; `backlinks` prints
paths linking to the named note. `check-links` prints missing `[[links]]` and
`![[embeds]]` as `path:line: missing ...` and exits with status 1 if any are found.
All paths in output are relative to the vault. Quote text and names containing spaces.

## Roadmap

1. **Done (0.4)**: everything above.
2. Later, if wanted: Obsidian canvas and bases files, link updates on rename, templates.

## Appearance

Corners follow Noctalia's shell corner-radius setting live, including square corners at zero.

## Package

The Arch package is **carnet-notes**: the AUR already has an unrelated `carnet`. The app, its
`carnet` command and its files keep the Carnet name, and the package conflicts with the AUR one
because both install `/usr/bin/carnet`.

## Build and run

```sh
meson setup build
meson compile -C build
meson test -C build --print-errorlogs
./build/carnet --vault ~/some/vault
```

### Windows

Carnet also runs natively on 64-bit Windows, with the same features. It needs Windows 10 version 1903 or later and has
been tested on Windows 11. It is built with [MSYS2](https://www.msys2.org). In its **UCRT64** terminal:

```sh
P=mingw-w64-ucrt-x86_64
pacman -S --needed patch $P-{gcc,meson,ninja,pkgconf,angleproject,stb,tomlplusplus,nlohmann-json,json-glib,gdk-pixbuf2,librsvg,webp-pixbuf-loader,pango,cairo,fontconfig,freetype,harfbuzz,glib2}
meson setup build
meson compile -C build
meson test -C build --print-errorlogs
python packaging/windows/bundle.py build dist/Carnet
```

The last command makes a folder with Carnet and every library it needs. It works on computers without MSYS2: copy
it anywhere and open `bin\carnet.exe`.

- Settings are in `%LOCALAPPDATA%\carnet\settings.json`, and the first vault is `Notes` in your user folder.
- `carnet.exe` is a windowed program, so a terminal does not wait for the commands under [CLI](#cli). In
  PowerShell, pipe them to see the output in order: `carnet search "#work" | Out-Host`.
- Notes keep plain line feeds, as on Linux and in Obsidian.
- Not tested yet: input methods (Chinese, Japanese, Korean), pasted and dropped pictures, and moving the window between
  screens with different scaling.

The toolkit draws through ANGLE (OpenGL ES on Direct3D). Its Windows support is in
`subprojects/packagefiles/luciole/lib/win32`, which implements the few Wayland and xkbcommon calls the toolkit makes.

## License

Carnet is free software: you can redistribute it and/or modify it under the terms of the GNU General Public License, version 3 or (at your option) any later version. See [LICENSE](LICENSE). Code from other projects keeps its original license; see Credits.

## Credits

Carnet was made by CommanderSouza: [github.com/CommanderSouza/carnet](https://github.com/CommanderSouza/carnet). This
copy starts from its version 0.9.20 and adds the Windows version.

Thanks to these open source projects:

- [Luciole](https://github.com/noctalia-dev/luciole) (MIT): the Noctalia UI toolkit Carnet is built on, pinned in `subprojects/`, with Lucarne's editor patches.
- [Noctalia](https://github.com/noctalia-dev/noctalia) (MIT): the desktop shell whose palette and look Carnet follows.
- [gdk-pixbuf](https://gitlab.gnome.org/GNOME/gdk-pixbuf) (LGPL-2.1-or-later): decodes the pictures in notes.
