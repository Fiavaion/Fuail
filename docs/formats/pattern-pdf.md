# The paper pattern (PDF)

What `fuail::io::export_pattern_pdf` (`fuail-core/include/fuail/core/pattern_pdf.hpp`,
`fuail-cli export-pdf`) prints (FR-EXP-05). PDF 1.7 with vector lines at 1:1 and the standard
Helvetica font; the file asks viewers not to scale it. The same project gives the same bytes.

## Layout

The pieces are placed side by side in rows, tallest first and never turned, so that every grainline
keeps its direction. For A4 and A3 the number of columns that needs the fewest pages is used.

- **A4, A3:** each page shows 190 × 270 mm (A4) or 277 × 393 mm (A3) of the pattern in a frame,
  10 mm from the paper's edges and 17 mm from the bottom. Neighbours share a 10 mm strip, printed
  grey on the page that goes underneath. Four diamonds, two on each join, sit on the strip's edge:
  whole on the lower page, cut in half by the frame of the page laid over it. A page with nothing
  on it is left out.
- **Page names:** rows are letters from the top, columns are numbers from the left. The footer says
  `Page B3 (7 of 27)`, and the strip names the page that goes over it.
- **First page:** what to do, the 100 mm test square, and a map of the pages.
- **Roll:** one sheet as wide as the roll (300 to 3000 mm; 914 mm by default) and as long as it
  needs, with the test square at the top. Above 5.08 m the PDF uses a larger `UserUnit`, as the
  format requires.

## Lines

| Line | Meaning |
|---|---|
| Thick, 0.4 mm | The cut line; the stitch line of a piece without seam allowances; holes |
| Thin, long dashes | The stitch line |
| Thin, short dashes | Internal lines and shapes |
| Very thick, dash and dot | The edge placed on the fold |
| Short stroke or V across the seam allowance | A notch |
| Small cross | A drill hole or marked point |
| Thin with an arrow head | The grainline |

Names print in Windows-1252, which covers English and Irish; any other letter prints as `?`.
