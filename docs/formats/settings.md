# Settings: per user and per machine

Fuáil reads two settings files. One belongs to the user and is written by the program. The other
belongs to the computer, is written by a technician, and is only ever read. Both are UTF-8 JSON,
and both work with no network.

| File | Windows | macOS |
|---|---|---|
| User settings | `%APPDATA%\Fuail\settings.json` | `~/Library/Application Support/Fuail/settings.json` |
| Machine settings | `%ProgramData%\Fuail\machine.json` | `/Library/Application Support/Fuail/machine.json` |

A `machine.json` in the program's own folder is used instead of the machine-wide one. That is how a
portable copy carries its settings.

## Machine settings (`machine.json`)

Every key except `schema` is optional. Comments (`//` and `/* */`) are allowed. In Windows paths,
write `/`, or double each `\`.

```json
{
  "schema": 1,
  // Read-only is fine: nothing is written there.
  "shared_library": "//server/fashion/fuail",
  "ffmpeg": "C:/Tools/ffmpeg/bin/ffmpeg.exe",
  "language": "ga",
  "update_notices": false,
  "ai": {
    "url": "http://ollama.lab:11434/v1",
    "model": "llama3.1",
    "ask_first": true
  }
}
```

| Key | Default | Meaning |
|---|---|---|
| `schema` | required | `1` |
| `shared_library` | none | A folder of files for everyone, where the file windows open; see below |
| `ffmpeg` | the one on `PATH` | Full path of the FFmpeg program used to make videos. Without one, a walk or turntable is still saved as pictures |
| `language` | `en` | `en` or `ga`, for users who have not chosen a language |
| `update_notices` | `true` | Whether About says where new versions are announced. Fuáil never looks for updates itself |
| `ai` | none | The language model for the fit tutor. Without it the program makes no network connection of any kind |
| `ai.url` | required in `ai` | An OpenAI-compatible server, `http://` or `https://`, up to and including `/v1` |
| `ai.model` | required in `ai` | The name the server knows the model by |
| `ai.ask_first` | `true` | Whether the tutor asks students what they think before it gives its own reading |

A file that is not valid, or has a value of the wrong kind, is ignored as a whole. The program then
starts with the defaults and says which key is wrong. Unknown keys are ignored.

### The shared library

| Subfolder | Holds |
|---|---|
| `fabrics` | Fabric files (`.fufab`), listed in the Fabric panel; see [fabric.md](fabric.md) |
| `bodies` | Body presets and size charts; see [body.md](body.md) |
| `motion` | Recordings and bone mappings; see [motion.md](motion.md) |

The folder may be a read-only network share. A missing subfolder counts as an empty one.

### Who may change it

Standard Windows users can create folders in `%ProgramData%`. If `%ProgramData%\Fuail` does not
exist, any user could therefore create it and set these values for everyone. The installer creates
it with read access for users. With a portable copy, create it the same way as an administrator.

## User settings (`settings.json`)

Written when something changes and when the program closes. Deleting it returns everything to how it
ships. A value that is missing or not understood falls back to its default, and the rest is kept.

| Key | Values | Default |
|---|---|---|
| `schema` | `1` | |
| `language` | `en`, `ga` | absent: the machine's, or else `en` |
| `ui_scale` | 1 to 2, on top of the screen's own scale | 1 |
| `theme` | `dark`, `high_contrast` | `dark` |
| `units` | `mm`, `cm`, `inch`: for display only, as projects always hold millimetres | `mm` |
| `navigation` | `blender`, `maya` | `blender` |
| `snap` | `points`, `edges`, `grid`, `angle` (true or false) and `grid_mm` | points and edges, 10 mm |
| `keys` | Shortcuts that differ from the standard, by action: `{"new": "F9", "redo": ""}` | `{}` |
| `layout` | `pattern`, `sew`, `drape`, `fabric`, `motion`, `present` | `pattern` |
| `arrangements` | Where the panels are in each layout the user has seen, in Dear ImGui's own text form | `{}` |

A shortcut is a letter, a digit or `F1` to `F12`, after any of `Ctrl+`, `Alt+` and `Shift+` in that
order. An empty one switches the shortcut off. One that is already taken by another action is left
out when the file is read.

## Unsaved work (`unsaved/`)

While a project has unsaved changes, a copy goes to `unsaved/<uuid>.fuail` beside `settings.json`
once a minute. `<uuid>.json` beside it notes the project's own path, the time and the number of the
process. Both are deleted when the project is saved and when the program closes normally. If they
are still there at the next start, and that process no longer runs, Fuáil offers to open the copy.
