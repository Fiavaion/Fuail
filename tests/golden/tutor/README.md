# Questions and answers of the fit tutor

For `tests/unit/tutor_answers_test.cpp` (PRD M6: over 200 tutor answers, no piece, seam or
measurement is mentioned that the project does not have, and every statement cites a finding).

- `<garment>.en.json` and `<garment>.ga.json`: what the tutor is asked about each faulty garment of
  `tests/golden/fit/`, in English and Irish (`docs/formats/fit-tutor.md`).
- `answers.jsonl`: one answer a line, exactly as a language model wrote it: the model, the question
  and the server's reply. The test puts each through the program's check, then looks for anything
  foreign in what is left by a second, plainer method.

The answers say nothing about how good the advice is. A fashion tutor judges that (PRD Q10).

## Recording them again

Needed when the question's form or the instructions change. Both cases are skipped otherwise.

1. `fuail-scene-tests -tc="write the tutor's questions" --no-skip` drapes the garments and writes
   the questions.
2. Delete `answers.jsonl`. With a server that speaks the OpenAI chat form, for example Ollama, set
   `FUAIL_TUTOR_URL` (up to and including `/v1`), `FUAIL_TUTOR_MODEL` and `FUAIL_TUTOR_TIMES` (how
   often to ask each question), then run
   `fuail-unit-tests -tc="record the tutor's answers" --no-skip`. It adds to the file, so it can be
   run again with another model.
