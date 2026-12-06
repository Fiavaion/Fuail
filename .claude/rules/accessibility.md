---
paths:
  - "fuail-app/**"
  - "fuail-render/**"
---
# Accessibility: WCAG 2.2 AA, adapted to a Dear ImGui desktop app (binding for any UI change)

Fuáil's UI is immediate-mode Dear ImGui on GLFW (D4), not HTML, so there is no DOM, no ARIA
and no browser accessibility tree. The WCAG intent still applies. A UI change that fails these
is not done, however good it looks.

## Non-negotiables

- **Keyboard (NFR-UX-03):** every tool, menu, panel and dialog is reachable and operable from
  the keyboard alone, in a logical order, with no traps; Escape closes popups and modals. Every
  user action is a named command (FR-APP-10), so it has a rebindable shortcut and can be run
  from a command palette. ImGui keyboard navigation (`ImGuiConfigFlags_NavEnableKeyboard`) stays
  on.
- **Visible focus:** the focused widget always has a visible highlight with a contrast of at
  least 3:1 in every theme. Never hide the nav highlight without an equivalent replacement.
- **Names:** every widget has a human-readable label from the string table (D17). Icon-only
  buttons carry a tooltip and a hidden label (the `##id` suffix is not a label). Use garment
  vocabulary, not simulation jargon (NFR-UX-01).
- **Contrast:** text at least 4.5:1 (3:1 for large text); widgets, borders and focus indicators
  at least 3:1 against their background. Check the default theme and the high-contrast theme.
- **Scaling (NFR-UX-03):** the UI works at every scale from 100% to 200%: no clipped text,
  overlapping widgets or controls pushed off-screen. Sizes come from font size and scale, never
  hard-coded pixels.
- **Target size:** interactive targets at least 24×24 px at 100% scale, or spaced so they
  can't be mis-hit.
- **Colour is never the only signal:** strain, pressure, penetration and painted-channel
  overlays (FR-VIS-03) offer colour-blind-safe ramps plus a legend with numbers, and warnings
  pair colour with an icon or text.
- **Status and errors:** long operations (simulation, import, export, AI estimates) show text
  progress. Errors say what failed and how to fix it, in the user's language, and never by
  colour alone. Every destructive action is undoable (NFR-UX-02).
- **Motion:** turntables and animated previews can be paused, and nothing flashes more than
  three times a second.
- **Text and language (NFR-UX-04):** every string comes from the `en` and `ga` tables, and the
  language switches at runtime (FR-APP-03). The bundled fonts cover Irish orthography (á é í ó ú
  and capitals). Irish text is often longer, so layouts must not clip it.

## This project

- **Known limit (D4):** ImGui gives screen readers very little. This is accepted, and is
  mitigated by D2: all functionality lives in `fuail-core` and is reachable through `fuail-cli`
  and the command registry. Don't make a feature reachable only through a canvas gesture; it
  needs a command too.
- **2D and 3D canvases** are custom-drawn: selection, navigation (FR-VIS-06) and tool use there
  need keyboard equivalents, such as cycling through pieces, seams and points, and nudging by
  value.

## How to verify (do it, don't assert it)

1. Run the app and go through the changed surface with the keyboard only: reach everything,
   see the focus, and check that Escape closes it.
2. Check it at 100% and 200% scale, in English and Irish, in the default and high-contrast
   themes.
3. Measure the contrast of the colours as rendered, and view overlays through a colour-blind
   simulation, or check the ramp against a known safe palette.
4. In the change summary, say which of these you checked and how.
