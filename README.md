# VRCA Tools

C++20 CLI for inspecting VRCA bundles and recovering editable Unity
2022.3.22f1 projects, including bundles stamped `2022.3.22f1-DWR`.
UnityCommon and DXBCSandbox are pinned submodules.

## Build

Requires CMake 3.20+, a C++20 compiler and zlib development files.

```sh
git submodule update --init --recursive
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure --no-tests=error
```

Install with `cmake --install build --prefix /path/to/install`. Keep the installed
`share` directory with the executable; it contains the Editor cache
bridge. Native bridge sources and standalone tests are in
`tools/unity-cache-bridge`. Build the bridge for each Editor host you distribute.

Read [AGENTS.md](AGENTS.md) and [STYLE.md](STYLE.md) before contributing.
Run `tests/unity/run.cmake` with CMake's `-P` option, an explicit `UNITY_EDITOR`,
and a new `TEST_DIRECTORY` to check Editor metadata recovery.

## Inspect and recover

```sh
build/vrca inspect avatar.vrca
build/vrca inspect avatar.vrca --match Body
build/vrca object avatar.vrca --id -123456789
build/vrca dump avatar.vrca --out new-object-directory
build/vrca animations avatar.vrca

cmake -P scripts/prepare-sdk.cmake
build/vrca convert avatar.vrca --out new-project \
  --sdk-root Files/Toolchains/VRChatSDK-3.7.2
```

Stored bundle paths, surviving container paths, hierarchy paths and generated
project paths are reported separately. Stripped original filenames cannot be
recovered reliably. Animation aliases preserve original CRC32 bindings and carry
explicit provenance. Missing SDK dependencies remain errors.

Exports clean appended object IDs and UUIDs from presentation names and filenames.
Hierarchy renames update animation bindings, Avatar paths and mesh bone hashes;
functional parameters, blendshape identifiers, shader names and object references
stay intact. `Recovery/names.json` records the original and exported names and path
hashes. Add `--preserve-name-ids` to keep the original names and ID-based filenames.
Short duplicate-name suffixes distinguish cleanup collisions without losing assets.
For rebuilt bundles with readable container paths, pass `--project new-project`
to `compare-shaders` or `compare-controllers`. The source-bound
`Recovery/asset-identities.tsv` supplies their original object identities.

Supply an unpacked shader folder, ZIP, `.unitypackage` or gzip tar archive:

```sh
build/vrca shader-inputs avatar.vrca --input shaders.unitypackage --out new-catalog
build/vrca convert avatar.vrca --out new-project \
  --sdk-root Files/Toolchains/VRChatSDK-3.7.2 \
  --shader-input shaders.zip --unity-editor /path/to/Unity
```

The Editor must be 2022.3.22f1 with the Windows build module. Repeat `--shader-input`
for compatible libraries. The workflow reconstructs original material locks,
compiles Windows D3D11 variants and compares every corresponding complete released
DXBC container literally. Source/include snapshots and compiler identities bind
accepted source to the actual compilation. Partial matches remain named dummies
with original properties, settings and serialized bytes. A zero-program shader
cannot establish a compilation claim.

Exports retain supplied base libraries and Editor resources. Recognized Thry
inspectors receive Unity Editor API updates and legacy RGBA-packer constructor
support; original source copies
and adaptation hashes are retained. Corroborated original material GUIDs preserve
optimizer relock names. Compatible shader forks can restore
original property metadata after reverting an edit, guarded by fingerprints of
the generated properties and shader body.

Original material values and derived mesh-cache bits are preserved during local
builds. The Editor cache bridge requires unchanged source assets and a complete,
unique match to Unity's live cache; edited meshes retain Unity's calculated data.
Inputs are immutable. Existing output paths are refused, and failed conversions
never publish partial projects. Exit codes: 0 success, 1 error, 2 usage, 3 incomplete
or mismatched. Conversion exports remain candidates until separately validated.

## Verify and package

Converted projects include `VrcaValidation.BuildAvatar` for a local Windows bundle
roundtrip and `VrcaShaderValidation.Build` for source-bound shader compilation.
Run them through Unity batch mode with `-buildTarget Win64`. Existing build or
inspection outputs must be moved aside before repeating a check.

```sh
build/vrca compare-shaders avatar.vrca --rebuilt project/ShaderInputBundles/shaders
build/vrca compare-controllers avatar.vrca --rebuilt project/AvatarBundles/avatar
build/vrca convert avatar.vrca --out new-project \
  --sdk-root Files/Toolchains/VRChatSDK-3.7.2 \
  --shader-evidence project/Recovery/ShaderEvidence
```

Package the recovered project's `Assets`, `Packages` and `ProjectSettings` folders.
Exclude generated caches and temporary builds. Shader equality, serialized
roundtrips and runtime behavior require separate checks.
