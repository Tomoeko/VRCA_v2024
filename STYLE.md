# C++ code style

These rules cover first-party C++, tests, build scripts, and small Unity Editor
helpers. Third-party and generated files retain their upstream conventions.
Use portable C++20 for the CLI. C adapters to UnityCommon use C11. Unity helpers
must use C# and APIs supported by Unity 2022.3.22f1.

## Readability and layout

- Use four spaces, UTF-8, LF, a final newline, and roughly 100 columns. Put opening
  braces on the declaration or control-flow line. Always brace control-flow
  bodies. Keep one statement and normally one declaration per line.
- Use `.hpp` and `.cpp`. Include the matching header first, then project headers,
  then standard headers. Headers include their own dependencies and use
  `#pragma once`. Keep implementation details out of public headers.
- Use namespace `vrca`, PascalCase for types, `snake_case` for functions, variables,
  members, and enum values, and `kPascalCase` for constants. Avoid global
  `using namespace`, reserved identifiers, and vague names such as `data2`.
- Prefer concrete names such as `serialized_file`, `path_id`, and `variant_count`.
  Preserve Unity's serialized names exactly. Do not name a candidate or an
  unchecked result as though it has passed verification.
- Use `auto` where the initializer makes the type clear. Make unchanged values
  `const`, and use `constexpr` for compile-time values. Prefer straightforward
  loops and standard algorithms to dense expressions or elaborate templates.
- Comments explain reasons, invariants, units, ownership, and format provenance.
  Do not narrate obvious statements. Document nontrivial API contracts.

## Design and control flow

- Give each module one responsibility. Separate CLI parsing, bundle access,
  serialization, asset inventory, project export, process execution, and checks.
- Prefer focused functions, explicit inputs, returned values, early validation,
  and visible orchestration steps. Extract meaningful operations rather than
  arbitrary chunks selected by line count.
- Search existing helpers first. Reuse UnityCommon for applicable formats and
  shared primitives; keep new 2022-specific policy separate from its certified
  2021 readers. Reuse DXBCSandbox for shader translation and compiler evidence.
- Share behavior only where input, ownership, failure, and output contracts agree.
  Avoid speculative frameworks, parallel validators, and copied parser logic.
- Use `enum class` for finite states and structs for known fields. Keep binary
  transformations separate from filesystem writes and external tool execution.

## Ownership, bounds, and failures

- Prefer the rule of zero, scoped owners, `std::vector`, `std::string`, and
  `std::unique_ptr`. Do not use owning raw pointers or manual `new`/`delete`.
  Wrap C resources immediately with a matching deleter. Resource owners must not
  accidentally copy. Use `[[nodiscard]]` for essential results.
- Use `std::span` and `std::string_view` for borrowed input, and document the
  backing lifetime. Do not retain views across reallocations or disposal.
- Use fixed-width integer types for wire fields and `std::size_t` for memory
  sizes. Decode endianness explicitly. Do not reinterpret unaligned file bytes as
  native structs or rely on structure padding, aliasing, or signed overflow.
- Check `offset <= size` before `count <= size - offset`. Check multiplication
  before allocation. Bound decompression, array expansion, recursion, and graph
  traversal. Validate narrowing conversions. Assertions cannot replace checks on
  external input, including in Release builds.
- Report unsupported layouts and unresolved dependencies explicitly. Throw
  contextual parse/I/O exceptions or return typed errors; never swallow errors
  and report success. Catch at boundaries where recovery or useful reporting is
  possible. Do not mark fallible work `noexcept`.
- Keep logs on stderr and machine-readable output on stdout. Include the failing
  operation and asset identity without dumping private payloads.

## Paths and reproducibility

- Treat bundle paths as untrusted. Reject traversal, root/drive prefixes, NULs,
  and output collisions. Distinguish logical Unity paths from host paths.
- Refuse existing output destinations. Stage beside the destination and publish
  only after generation succeeds. Failure must preserve inputs and user files.
- Use deterministic ordering and versioned JSON reports. Record content hashes
  and actual tool versions; timestamps alone cannot identify tested inputs.
- Preserve floating-point bits, serialized IDs, GUID mappings, array order, and
  dependency links. Never round values for prettier output.
- Use argument arrays for subprocesses, with exit-code checks, deadlines,
  cancellation, and bounded output. Drain both output streams concurrently.
  Use Release wibo for D3D compilation.

## Unity and shader contracts

- Preserve `.meta` GUIDs and script references. Keep Editor code out of runtime
  assemblies, pin required SDK packages, and preserve serialized script fields.
- Preserve ShaderLab properties, tags, pass order, keywords/scopes, fallbacks,
  render state, resource bindings, constant-buffer packing, precision,
  instruction order, and literal bits. Cosmetic cleanup cannot alter bytes.
- Keep source generation separate from verification. Exactness means equal
  lengths and literal equality of complete corresponding recompiled DXBC
  containers. Hashes document provenance and do not replace byte comparison.
- Gate project shader source on complete verification of the actual source used
  by the compiler. Emit named dummies for missing, partial or mismatched evidence.
  Preserve all retrievable metadata and bytes in comments without allowing
  untrusted names or strings to escape their ShaderLab or comment context.
- Report source export, Unity import, shader equality, rebuilt references, and
  runtime observations separately. Missing checks remain unverified.

## Tests and review

- Test meaningful behavior: malformed inputs, missing references, hostile paths,
  collisions, failed publication, and changed shader bytes. Do not mirror
  implementation details or reduce the requested validation denominator.
- Keep controlled fixtures in Git and private corpus evidence in `Files/Reports/`.
- Build with warnings as errors, run affected tests, use address/undefined
  sanitizers for parsers, verify formatting, and run `git diff --check`.
- Keep mechanical and behavioral changes separate. Preserve unrelated changes
  and document limitations alongside the feature they affect.

## Sources

Project policy is informed by the
[C++ Core Guidelines](https://isocpp.github.io/CppCoreGuidelines/CppCoreGuidelines),
[LLVM coding standards](https://llvm.org/docs/CodingStandards.html),
and Unity's [asset metadata guidance](https://docs.unity3d.com/2022.3/Documentation/Manual/AssetMetadata.html).
Byte-preservation contracts take precedence over cosmetic conventions.
