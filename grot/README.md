# grot

**grot, the Hermit workshop.**

`grot` is a minimal, quiet 3-column workbench built in Hermit on top of
the real Hermit compiler (`compiler.loader`, `compiler.parser`,
`compiler.ast`), with a thin platform UI bridge (`ui/ui.h`) and native
frontends for both platforms:

- **macOS (`ui/macos/`)** — Native Swift, SwiftUI, AppKit, and
  CoreGraphics frontend (`grot.app` + CLI `grot`) running single-threaded
  on Thread 0 alongside the Hermit core.
- **Linux (`ui/gtk/`)** — Native GTK4, `libadwaita-1`, Cairo, and Pango
  frontend.

## Building & Running

```console
make -C hc
make -C hermit
make -C grot
./grot/grot hermit
```

On macOS, `make -C grot` also packages `grot/grot.app`:

```console
open grot/grot.app
# or pass a folder directly:
./grot/grot hermit
```

Headless workspace summary works on both platforms without initializing
any GUI toolkit:

```console
./grot/grot --summary hermit
```

## Shortcuts

- `⌘O` / `Ctrl+O` — Open folder
- `⌘K` / `Ctrl+K` or `/` — Quick jump to any module, type, or function
- `⌘R` / `Ctrl+R` — Reload workspace
- `⌘+` / `⌘-` / `⌘0` / `⇧⌘0` — Zoom in, zoom out, actual size, fit map (macOS)
- `⌥⌘S` / `⌥⌘I` — Toggle module rail / inspector (macOS)
- `Esc` — Return to System Map / clear selection
- Trackpad pan & pinch-to-zoom · Drag canvas — Pan · Scroll — Zoom · Double-click module — Open source
