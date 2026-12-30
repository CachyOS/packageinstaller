# cachyos-packageinstaller

A small app store for CachyOS: browse, install, remove and update packages from
the CachyOS and Arch repositories, build packages from the AUR, install
Flatpak apps and add AppImage files to the menu.

- **Repositories** are read directly through libalpm; nothing runs as root until
  you confirm an operation.
- **Icons and app metadata** come from the system AppStream catalog
  (`archlinux-appstream-data`, and any other catalog in `/usr/share/swcatalog`).
  Packages without AppStream data fall back to the icon theme and then to a
  generated tile, so every package has an icon.
- **AUR** is opt-in. Search and PKGBUILD review happen in the app; building is
  delegated to `paru`. A package is cloned for the review, and that checkout is
  what gets built, so a later change in the AUR cannot slip in. AUR packages it
  depends on are reviewed in the same way; paru is started so that it cannot
  fetch anything else from the AUR. Once enabled, the AUR page lists the installed AUR
  packages that have a newer version. Each update is reviewed like an install;
  "Review and update all" walks through the reviews and builds the accepted
  packages in one go.
- **Flatpak** is opt-in as well and needs no extra build dependency: the app
  reads the AppStream catalogue Flatpak keeps for its system-wide remotes and
  runs the `flatpak` command to install (system-wide), remove and update apps.
  Flatpak asks for permission itself. The Flatpak page lists the installed apps
  and their updates; remotes other than Flathub are used if they are set up, but
  are not managed here.
- **AppImage** is opt-in too. There is no catalogue: a file you downloaded
  (picked, dropped on the page, or given as `cachyos-pi file.AppImage`) is
  copied to `~/Applications` and gets a menu entry and an icon, all as your
  user. Reading the name and icon runs the file's own extractor, so the page
  asks first. The menu entries carry a mark and are the only record; adding a
  newer file of the same app replaces the old one.
  A file can also be taken from a project on GitHub ("From GitHub…", a link
  like `https://github.com/owner/project`): the AppImage of its newest release
  is downloaded, the menu entry remembers the project, and a newer release is
  shown as an update on the page. GitHub is asked at most every six hours, or
  when "Check for updates" is pressed; nothing is replaced without a click.
  Releases are not signed: the download is only compared with the size and
  checksum GitHub lists for it.
- **PKGBUILD check**: the review page marks lines a reviewer should look at
  (see below). It is a reading aid and never declares a package safe.
- **Appearance**: the settings page switches between colour themes (four of our
  own plus Nord, Dracula, three flavours of Catppuccin, Tokyo Night, Solarized,
  Gruvbox, Rosé Pine and Everforest, credited in `THIRD-PARTY.md`) and between
  light, dark and following the desktop. You can also [add a theme](#custom-themes).
  To see the desktop through the window, turn on **Transparent background**
  under **Settings → Appearance** and restart the app. Adjust the opacity
  from 30% to 100%. Your compositor controls whether the background blurs.
- **Privileges**: the GUI runs as the user. Package operations go through
  `cachyos-pi-helper`, a tiny pkexec helper that only accepts
  `install`, `remove`, `replace`, `upgrade`, `mark-dependencies` and `rate-mirrors` (which runs
  `cachyos-rate-mirrors`), plus the three pacman calls paru makes to
  install what it built. paru is started with the helper in place of sudo, so one
  authentication covers a whole AUR build. Each operation has its own polkit
  action and prompt: being allowed to install from the repositories does not
  allow installing a package file. pacman runs in a session of its own and is
  never interrupted. Replacing conflicting packages requires a fresh authorization.
  After installing new optional dependencies, the app requests separate authorization
  to mark them with `pacman -D --asdeps` so they can be cleaned up as orphans.
  For an upgrade or replacement, the helper reads the configured hook directories
  with pacman-conf and adds a temporary rule for that transaction. While holding
  the database lock, pacman stops if it would remove an unapproved package.
  When replacing packages it also checks incoming names against the preview.
  If a refresh changes these lists, open the preview again to review the changes.

## Screenshots

| | |
| --- | --- |
| ![Start page with the CachyOS picks](screenshots/discover.png) | ![Package details with AppStream screenshots](screenshots/details.png) |
| Start page | Package details |
| ![AUR review page with the findings of the PKGBUILD check](screenshots/aur-review.png) | ![AUR page listing updates for installed AUR packages](screenshots/aur-updates.png) |
| PKGBUILD review with the automatic check | Updates for AUR packages |

## Dependencies

Build:
```sh
sudo pacman -S --needed base-devel cmake git ninja qt6-base qt6-declarative qt6-tools appstream-qt pacman elfutils vulkan-headers
```

Qt 6.10 or newer and a C++26 compiler (GCC 15+, Clang 20+) are required.

Runtime: `qt6-declarative`, `appstream-qt`, `archlinux-appstream-data`, `polkit`, `elfutils` (if built with libdw),
`kimageformats` (the Arch icon cache is JPEG XL). Optional: `paru` and `git` (AUR review and builds),
`flatpak` (Flatpak apps), `fuse2` (most AppImages need it to start), `pacman-contrib` (`checkupdates`, to see updates without refreshing the system
databases), `cachyos-rate-mirrors` (ranking the mirrors from the settings).

## Building

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr
cmake --build build
sudo cmake --install build
```

An uninstalled build can be run as `build/cachyos-pi`; without the installed
helper it runs `build/cachyos-pi-helper` through pkexec's generic prompt.

Run the tests with `ctest --test-dir build`.

To translate a packaged name or hint, list its ID in
[`i18n/theme-ids.ts`](i18n/theme-ids.ts) and run
`cmake --build build --target update_translations`. For example,
`theme.classic.hint` refers to `hint` in [classic.json](themes/classic.json).
Keep the ID as the source so untranslated labels fall back to JSON.
Review translations when the English wording changes. Changing the text
doesn't change the ID.

## Custom themes

Give each theme a directory under `~/.config/CachyOS/cachyos-pi/`, beside
the existing `~/.config/CachyOS/cachyos-pi.conf` settings file. If you set
`XDG_CONFIG_HOME`, use that directory in place of `~/.config`.

For example, save this as
`~/.config/CachyOS/cachyos-pi/nord-violet/theme.json`.

```json
{
    "name": "Nord Violet",
    "extends": "nord",
    "dark": { "accent": "#b48ead" },
    "hero": { "image": "none" }
}
```

Click **Settings → Reload themes**, then select **Nord Violet**. This changes
the dark accent and hides the banner image in both modes. The rest comes
from Nord. The app reads theme JSON at startup and on manual reload.

- **Inheritance** uses the filename of one packaged theme without `.json`.
  Only packaged themes can be parents. User IDs use the directory name with
  a `user/` prefix, so `nord` and `user/nord` can coexist. Changing the
  display name keeps the saved selection.
- **Standalone themes** provide all colours and the banner without
  `extends`. Copy [classic.json](themes/classic.json) or another file from
  `/usr/share/cachyos-pi/themes/` into your directory as `theme.json`.
  Change `name` and optionally add a `hint` or `author`. Use UTF-8 JSON up
  to 64 KiB. Unknown and duplicate keys are errors.
- **Colours** use `#RRGGBB` or `#AARRGGBB`. The two palettes are `dark` and
  `light`. The dialog overlay (`scrim`) and home banner (`hero`) apply to
  both. When overriding `hero.stops`, supply all three gradient colours.
- **Artwork** can be `builtin:cachyos-pi`, `builtin:cachyos-logo`, `none`,
  or a filename such as `banner.png` next to `theme.json`. Omit `hero.image`
  to inherit it. Home loads the image asynchronously. After replacing an
  image at the same path, choose **Reload themes** in Settings and return
  to Home. Missing or unreadable artwork leaves the gradient visible.

Settings reports invalid theme JSON. If an edit breaks the active theme, the
last valid version stays visible until you fix the file and reload. If the
theme is deleted or unavailable at startup, the app displays Classic.
Only Classic also has an embedded copy.

## Translations

The interface is translated with Qt's `.ts` files in `i18n/`. English is the
source language; `cachyos-pi_en.ts` only carries the plural forms and is kept
that way automatically.

```sh
cmake -S . -B build
cmake --build build --target update_translations
```

After translating, a normal build compiles the `.qm` files and embeds them in
the binary. The language is chosen in the settings and applied without a
restart. To offer another language, add a `cachyos-pi_<code>.ts` file to
`i18n/`: the build picks up every catalogue in that folder, and the settings
page lists every translation that is embedded.

`Follow the system` asks Qt for the session's preferred UI languages
(`QLocale::system().uiLanguages()`, which already covers `LANGUAGE`, `LC_ALL`,
`LC_MESSAGES` and `LANG`), takes the first one we ship a catalogue for and
falls back to English. It is resolved when the application starts, so a
language change in the desktop's settings applies at the next start, as it does
for other applications.

## PKGBUILD check

`src/pkgscan.*` looks at the PKGBUILD, the install scriptlet and other scripts
shipped with an AUR package, plus the package's AUR record. It only reads text:
nothing from the package is sourced or executed. Findings have three levels:

| Level | Examples |
| --- | --- |
| Dangerous | download piped into a shell, decoded-and-executed text, reverse shells, access to SSH keys or browser data, edits to sudoers |
| Check | downloads without checksum, downloads outside `source=()`, `eval`, `sudo` in a build, writes outside `$pkgdir`, setuid bits, enabled services, orphaned or very new packages, look-alike names |
| Note | unpinned VCS sources, outdated checksum types, commands at the top level, changed maintainer |

The check knows common tricks only. No findings does not mean that a package is
safe, which is why the review checkbox stays for every package.

The same check is available on the command line:

```sh
cachyos-pi-scan path/to/package        # directory with a PKGBUILD
cachyos-pi-scan --json path/to/PKGBUILD
```

It exits with 0 (nothing or notes), 1 (something to check), 2 (dangerous
pattern) or 3 (unreadable). The package record and name checks need the AUR and
the package database, so they are only done in the app.

## Layout

| Path | Contents |
| --- | --- |
| `src/alpmdb.*` | read-only libalpm access |
| `src/catalog.*` | AppStream catalog, merged into the package list |
| `src/themecatalog.*` | theme discovery, artwork and reloads for QML |
| `libpi/include/pi/theme.hpp` | Qt-free theme format and inheritance |
| `themes/` | packaged colour palettes and home banners |
| `src/iconprovider.*` | `image://pkgicon/<name>` icon lookup |
| `src/localization.*` | the chosen language, translation files and locale |
| `src/packagemodel.*` | list model and search/category filter |
| `src/aurclient.*` | AUR RPC search, details and PKGBUILD download |
| `src/flatpakclient.*` | Flatpak catalogue, installed apps and updates |
| `src/appimageclient.*`, `src/appimagedesktop.*` | AppImage files: add, list, remove; menu entry rewriting |
| `src/appimagesource.*` | AppImages from GitHub releases: links, release answers, which file to take |
| `src/pkgscan.*` | static PKGBUILD and script check |
| `src/scan/` | the `cachyos-pi-scan` command line tool |
| `tests/` | unit tests for the check, the AppImage menu entries and `pkglist.yaml` |
| `src/transaction.*` | plan → confirm → run state machine |
| `src/helper/` | the pkexec helper |
| `qml/` | the user interface |
| `pkglist.yaml` | the curated "CachyOS picks" on the start page |
| `org.cachyos.cachyos-pi.metainfo.xml` | AppStream metadata for software centres |
| `THIRD-PARTY.md` | credits and licences of bundled code and the community colour palettes |
| `screenshots/` | the pictures in this file |
