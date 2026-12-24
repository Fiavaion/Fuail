# Fit report garments

One fitted dress for the built-in body, and the same dress with one thing wrong at a time (FR-AI-02
stage 1, M4 criterion C18). `tests/scenes/fit_report_test.cpp` drapes each for 8 seconds and checks
the first finding. Written by `tools/samples/make_fit_garments.py`; released CC0.

| Garment | What is wrong | First finding |
|---|---|---|
| `control` | Nothing | None at all |
| `waist_small` | The waist is cut smaller than the body | Too tight, waist |
| `hip_tight` | The hip and high hip have too little width | Too tight, hip |
| `bust_tight` | The bust and underarm have too little width | Too tight, bust |
| `sleeve_tight` | The sleeves are narrower than the upper arm | Too tight, upper arm |
| `back_long` | The back is 100 mm too long above the waist, eased onto the front | Extra length, waist, back |
| `hem_off_level` | The front is 50 mm longer at the hem | Hem, front |
| `side_seam_swings` | The front has width that belongs to the back | Side seam |
| `off_grain` | The front is cut off the grain | Centre line, front |
| `collar_plain` | A stand collar in plain poplin, without interfacing | Collapse, neck, front |
