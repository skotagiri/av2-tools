# av2_mux

Mux AV2 elementary bitstreams into MP4/ISOBMFF containers.

## Build

Requires enabling the container tools during CMake configuration:

```bash
cmake -S . -B mybuild -DBUILD_CONTAINER_TOOLS=ON
cmake --build mybuild -j
```

This fetches MPEG's libisomedia reference implementation automatically.

## Usage

```bash
# Mux an AV2 elementary stream into MP4
./av2_mux input.obu -o output.mp4

# Override frame rate
./av2_mux input.obu -o output.mp4 --fps 60

# Force colour metadata when the bitstream has no CI/LCR/OPS color info
./av2_mux input.obu -o output.mp4 --colr-override 1:13:1:0

# Control samples-per-chunk in stsc
./av2_mux input.obu -o output.mp4 --samples-per-chunk 60

# Verbose mode prints every meaningful muxing step
./av2_mux input.obu -o output.mp4 -v
```

See `--help` for the full flag list.

## Encryption keyspec (`-k`, `--keyspec`)

Needs a build with `BUILD_ENCRYPTION_TOOLS=ON`. The JSON file holds `scheme` (`cbcs`), `pattern`,
`keys` and optionally `pssh`, plus the layer-to-key rules in one of two forms:

- `layer_key_association`: one array of rules for the whole stream.
- `layer_key_associations` and `key_rotation`: several rule sets with an `id`, and the samples that
  use each. Ranges are 0-based, in decode order, inclusive, listed from sample 0 without gaps or
  overlap. Only the last range may omit `to`. A single association needs no `key_rotation`.

```json
"layer_key_associations": [
  { "id": 0, "rules": [ {"protected": true, "kid": "<K1>"},
                        {"xlayer_id": 1, "protected": true, "kid": "<K2>"} ] },
  { "id": 1, "rules": [ {"protected": true, "kid": "<K3>"} ] }
],
"key_rotation": [
  { "samples": {"from": 0,  "to": 47}, "layer_key_association_id": 0 },
  { "samples": {"from": 48},           "layer_key_association_id": 1 }
]
```

Each rule set needs a catch-all rule (no layer fields). The one that covers sample 0 sets the track
default in `tenc`. Samples whose protection differs get `seig` sample groups.

All container metadata of an encrypted file (`sinf`/`tenc`, `seig` groups, `senc`, `saiz`, `saio`
and the offsets between them) is written by libisomedia, pinned in the top-level `CMakeLists.txt`.
A track can mix keys whose IV sizes are 8 and 16 bytes only if one of them uses a constant IV: a
`senc` box holds a single per-sample IV size.
