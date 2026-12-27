# Parametric body (runtime data)

`body.fuavatar` is baked by `tools/bake_avatar/bake_avatar.py` from MakeHuman assets (base mesh,
rig with bone heads, tails and rolls, skinning weights, macro targets, the 20 `measure-*`
modifier target pairs and the T pose) released under CC0 1.0 and fetched from MPFB2 at a pinned
commit; `tools/bake_avatar/sources.json` lists every file with its SHA256. The relaxed pose and
the landmark rules are authored for this project. Format (version 2): `docs/formats/avatar-runtime.md`;
design: `docs/adr/0006-avatar-runtime-v2.md`. Licence audit: `docs/spikes/spike-c-avatar.md` and
`THIRD_PARTY.md`.
