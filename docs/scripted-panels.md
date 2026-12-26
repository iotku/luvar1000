# Scripted panels

A panel that a JavaScript program draws and runs. The names and calls are those of the *Spider Monkey Panel* component
for foobar2000, so that scripts made for it have a chance to work here.

**Whether real scripts and themes by others work is UNVERIFIED.** None were at hand. All that was tried are samples and
tests of our own, written from the component's public documentation.

## Drawing

The calls of GDI and GDI+ are drawn by Qt. `src/ui/script/graphics.h` has them, and needs no JavaScript engine.

| | |
|---|---|
| Colours | `0xAARRGGBB`, also as the negative numbers that bit operations give. All calls mix half-transparent colours. |
| Shapes | Rectangles, rounded ones, ellipses, polygons, lines and gradients. `SetSmoothingMode` 2 and 4 smooth the edges. |
| Text | `GdiDrawText` with the `DT_` flags, `DrawString` with those of GDI+. Both use the same renderer, so they look alike. |
| Pictures | `DrawImage` with angle and transparency. `SetInterpolationMode` 5 shows the pixels, all others are smooth. |

What differs from Windows:

- Letters have other widths, and fonts such as *Segoe UI* are replaced by the system's if they are not installed.
- On screens with high resolution the panel counts in the desktop's units, and text and lines stay sharp.
- `StackBlur` and `GetColourScheme` use methods of our own; results are similar, not the same.
- The pictures of one panel may take 512 MB, and each side 16384 pixels.
