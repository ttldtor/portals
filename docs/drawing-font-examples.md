# Bundled drawing fonts in a terminal application

The optional Portals drawing component provides measured glyph rendering. The following Reader examples compare its bundled Serif, Sans and Mono faces with the same labels. Reader performs the diagram layout and uses SIXEL to display the resulting raster.

| Face | Light palette | Dark palette |
| --- | --- | --- |
| Serif | ![Light Serif](images/drawing-fonts/light-serif.png) | ![Dark Serif](images/drawing-fonts/dark-serif.png) |
| Sans | ![Light Sans](images/drawing-fonts/light-sans.png) | ![Dark Sans](images/drawing-fonts/dark-sans.png) |
| Mono | ![Light Mono](images/drawing-fonts/light-mono.png) | ![Dark Mono](images/drawing-fonts/dark-mono.png) |

These are decoded fragments of actual Reader SIXEL output, composited on the captured terminal background so the documentation viewer cannot change the theme.

## Wide and narrow states

![Wide and narrow diagram states](images/drawing-fonts/width-states.gif)

This is a slide show of captured checkpoints, not continuous video: wide layout, narrow layout, then the narrow layout after End and Home. It demonstrates the retained states, not scrolling smoothness.

## Complete reference-terminal frames

![Light reference terminal](images/drawing-fonts/light-terminal.png)

![Dark reference terminal](images/drawing-fonts/dark-terminal.png)

Full frames replay the captured output in xterm on Xvfb at 112 columns. They are reference-terminal screenshots, not physical Windows Terminal screenshots. Some terminal-font symbols are absent in the reference font; the diagram glyphs are rendered by the selected drawing face.

The checks cover both palettes, all three bundled faces, short/long labels and narrow layouts. They do not establish support for additional Mermaid constructs or qualify every physical terminal.
