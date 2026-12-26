# The fit tutor

The Fit panel's second stage (FR-AI-02): a language model explains what the findings of the
[fit report](fit-report.md) mean together, and picks which alterations to try first. It needs an `ai`
endpoint in the machine's configuration ([settings.md](settings.md)). Without one the panel shows the
report and a note, and the program opens no connection of any kind (D16, D23).

The code is `fuail/core/alterations.hpp` (what to change), `fuail/core/tutor.hpp` (what is asked and
what of the answer is shown) and `fuail/core/endpoint.hpp` (the connection).

## Who does what

The model never writes an edit. The program works out the possible alterations from the pattern and
the findings, tries each on a copy, and keeps those the project accepts. The model chooses among them
by number and says why. So an edit can only ever name pieces and seams that exist, and does exactly
what its preview shows.

| Alteration | For | What it does |
|---|---|---|
| Let out | too tight, stretched, presses hard | Moves both edges of every seam round the body at that height outwards, by equal shares of what is lacking (20 mm in all where the report cannot say). The new line runs in a smooth curve from the ends of the edge |
| Shorten | extra length | Folds out length across the piece at the height of the folds: what it is longer than its neighbour where it was eased in, otherwise the spare length, off all the pieces round the body there |
| Level the hem | hem | Raises the low part of the hem in a smooth curve. Each end comes up by what its side seam is longer than the seam's other side |
| Move the side seam | side seam | Takes width off one piece at the hem and gives it to the other, running to nothing at the top |
| Turn the grainline | centre line | Turns the grainline to where it hangs straight; offered only when it is off by 1.5° or more |
| Interfacing | collapse | Fuses medium interfacing to the piece, or the next firmer one than it has |
| Open the seam | drag lines | No edit: the student opens the nearest seam on the body and measures the gap |

Each edit is one `pattern.steps` command, so one undo takes it back. Of a linked pair of pieces both change, and with them the
pieces sewn to either. With each of the test garments
in `tests/golden/fit/`, the alteration for the planted fault is made, the garment is draped again and
the fault is gone (`tests/scenes/fit_report_test.cpp`).

## What is asked

`POST <url>/chat/completions` with the model's name, fixed instructions and one JSON object, in the
language of the window:

- `findings`: F1 to F6 at most, the most severe first: place, words, whether slight or clear, and
  the pieces;
- `alterations`: A1 and on, for those findings, in words;
- `pieces` with their fabric and number of darts, `seams` with the pieces they join, `fabrics` with
  their weight and stiffness;
- `body`: the measurements; `ease`: the garment's length and the room at each;
- `knowledge`: the entries of the [fitting knowledge base](../fitting-kb/README.md) for the findings.

Nothing else is sent: no pictures, no file names, no identifiers, and not what the student typed when
the panel asked for their own view. The answer's form is fixed with a JSON schema
(`response_format`), whose lists of finding and alteration ids are those of the question. Redirects
are not followed, and no cookies, proxy or sign-in are used.

## What is shown

Before a statement is shown it has to pass these checks against the question. One that fails is
dropped, and the panel says how many were.

- It cites at least one finding, and every finding it cites or mentions exists.
- Every word for a part of a garment or a measurement (collar, cuff, dart, knee…, in English or
  Irish) also occurs in the facts of this garment. The knowledge base does not count as a fact.
- Every seam it names by number, in digits or in words, exists. A seam called by name ("side seam") must be called that in
  the facts.
- Every number in it occurs in the facts.

What passes is tidied, since small models pad: ids in the text go, with the sentences built on them,
and so do sentences said twice and a last one cut off by the length limit. At most three stay.

The checks are strict on purpose: a true statement is sometimes dropped, for example one that works
out a sum. If nothing is left, the panel says so and offers to ask again. If the model chose no
alteration that exists, the first one is offered without a reason.

A model that writes good English may write poor Irish. The checks do not judge the language or the
advice; a fashion tutor does that before release (PRD Q10).
