# Commit 12.15: File Icons

## The Feature

- **One icon in three colors.** Every cherimoya file shows the same cherimoya, colored by what kind of file it is: green for a `.moya`, amber for a `.toya`, and purple for a `.poya`. The `.toya` icon used to be the green one with a check in its corner.
- **An icon for `.poya`.** VS Code gives `.poya` files their purple icon, ready for the proof files of concept 13.
- **Icons in Zed.** The Zed extension has an icon theme, Cherimoya, chosen with `icon theme: toggle`, which gives the three file types the same icons as VS Code.

## Why

- **Color says the kind, the shape says the language.** The three kinds of file are one language, so they share one shape, and a color tells them apart at a glance in a file tree. A badge is too small to read at a file tree's size, which is why `.toya`'s check went.
- **`.poya` gets its icon before its language.** The icon is cheap and settles how the three files look together now, while proofs come in 13.
- **Zed needs a theme.** A Zed extension can't give a language a file icon. Only an icon theme maps files to icons.

## Implementation

### Editors

- **The icons.** `editors/vscode/icons/` holds `moya.svg`, `toya.svg`, and `poya.svg`, the same drawing filled `#69ad52`, `#d99a2b`, and `#8e6bd1`.
- **VS Code.** `package.json` adds a `cherimoya-proofs` language for `.poya` with `poya.svg` as its icon. It isn't in the language server's document selector, since `cheri` can't read a proof file yet.
- **Zed.** `editors/zed/icon_themes/cherimoya.json` defines a dark and a light theme, both mapping the `moya`, `toya`, and `poya` suffixes to copies of the icons in `editors/zed/icons/`, since a theme's paths are read from the extension's own directory.
- **The grammar's commit.** `extension.toml` names 5.3's commit, whose grammar has `nan` and typed arm names.

### Docs

The README's editor section describes the colors and the Zed icon theme.

## Tests

None run. The icons and the theme are data, and the JSON in `package.json` and the theme parses.

## Current Limitations

- **Only cherimoya's files have icons in the Zed theme.** Zed's documentation doesn't say whether an icon theme falls back to the default icons for files it doesn't name, so with the theme on, other files may lose theirs until it gets a default icon.
- **The icons are copied** into the Zed extension, so a change to one has to be made in both places.
- **`.poya` has no language yet**, only its icon, until concept 13.
