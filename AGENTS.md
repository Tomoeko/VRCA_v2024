# Contributor guidance

Read [STYLE.md](STYLE.md) before changing project code. The goal is a first-party
C++20 command-line tool that inspects VRCA bundles and reconstructs editable Unity projects for
VRChat's Unity 2022.3.22f1 player family, including bundles stamped `-DWR`.

## Working tree and dependencies

- Inspect Git status first and preserve unrelated changes. Do not commit or push
  unless requested. Never include private avatars, generated projects, binaries,
  logs, credentials, or machine-specific paths in commits.
- The user authorizes tested DXBCSandbox commits directly on its `main` branch.
  Do not create custom branches there. Validate the proposed commit in a detached
  checkout and exclude unrelated working-tree edits before updating its submodule pin.
- Keep downloaded research, repositories, SDKs, and editors in named subfolders
  of ignored `Files/`, with origin, version, license, and SHA-256 where applicable.
- Remove superseded generated projects, build trees, and detached research
  checkouts after their replacements are validated. Retain the latest candidate,
  active validation projects, required toolchains, and compact evidence reports;
  record artifact identities before cleanup instead of keeping numbered full copies.
- Implement the CLI and recovery logic in first-party C++. Reuse UnityCommon
  primitives and DXBCSandbox shader APIs where their contracts apply. Pin
  dependencies. Keep third-party source and licenses intact.
- Treat `Files/` input bundles as immutable evidence. Hash them before and after
  conversion. Refuse to overwrite existing output. Publish from a sibling staging
  directory only after export and report generation finish.
- DXBCSandbox and wibo are separate repositories with their own AGENTS.md files.
  Follow those files before changing either repository. Preserve DXBCSandbox's
  Unity 2021.3.35f1 behavior and existing uncommitted work. Use wibo's **Release**
  executable for D3D compilation; keep its fixture-first Wine baseline workflow.

## Correctness and evidence

- Distinguish stored bundle paths, asset container paths, hierarchy paths, and
  generated export paths. Do not invent original filenames that the build stripped.
- Preserve object identities, references, hierarchy, meshes, textures, animation,
  blendshapes, material properties, render state, and script field values.
- Generated animation binding aliases must preserve the original CRC32 and carry
  explicit provenance. Prefer available input names. Never count an alias as a
  recovered original spelling or as target runtime proof without native checks.
- Missing SDK types or assemblies are unresolved dependencies, never a reason to
  silently delete components or replace behavior with stubs.
- Keep the source player stamp separate from the supported Editor version:
  `2022.3.22f1-DWR` is not proof of a downloadable Editor with that suffix.
- Shader acceptance requires recompiling recovered source and comparing every
  byte of every corresponding complete released DXBC container. Bind evidence to
  shader, pass, stage, keywords, backend, and tier. Report missing, unsupported,
  extra, or mismatched variants. Never inject original bytecode into compiler
  results, normalize differences, or drop failures to obtain a passing result.
- Project exports contain a complete recovered shader only after whole-shader
  verification bound to the actual compiled source. Otherwise emit a dummy with
  the original shader name, editable recoverable properties, decoded settings,
  and original serialized bytes. Preserve material references and explicitly
  label the dummy; a subset of matching variants is insufficient. Preserve
  upstream licenses and bind folder/archive candidates and their include closure
  to actual compilation evidence; a version or name match alone is insufficient.
- Source export, Unity import, exact shader compilation, rebuilt-bundle structure,
  and visual/runtime behavior are separate checks. Unrun checks stay unverified.
  A preview image or successful export does not establish full reconstruction.

## Validation and handoff

- Build in Release and run focused positive and negative tests for changed
  parsing, path handling, references, publication, and byte comparison contracts.
- Use synthetic names, independently generated IDs, and controlled payloads in
  tracked tests. Keep private avatar names, identities, and corpus data in ignored
  `Files/` validation inputs and reports.
- Validate the real target inventory and exported project. Use the correct Unity
  editor and Windows D3D11 build target for relevant import/build checks.
- For byte-affecting DXBCSandbox changes, run its affected portable tests and
  2021.3.35f1 compiler regression checks before committing there.
- Keep actionable status and reproducible commands in README.md. Keep private
  detailed evidence under `Files/Reports/`. Report concrete limitations honestly
  and continue independent work when one validation step is unavailable.
