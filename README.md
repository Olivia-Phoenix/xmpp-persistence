# xmpp-persistence

A C11 persistence library for XMPP message archives, room state and room
archives, implementing the attached specification.

**Status: scaffold.** This repository currently contains the CMake project,
license, specification and implementation plan. The persistence API is not
implemented yet.

## Layout

- `include/` — public headers
- `src/` — library sources
- `tests/` — test suite
- `docs/xmpp-persistence-spec.md` — specification (source of truth)
- [`docs/superpowers/plans/2026-12-24-xmpp-persistence.md`](docs/superpowers/plans/2026-12-24-xmpp-persistence.md) — implementation plan

## Build

Requires a C11 compiler and CMake 3.16 or newer.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build
ctest --test-dir build --output-on-failure
```

Options:

- `XMP_BUILD_TESTS` (ON)
- `XMP_WARNINGS` (ON)
- `XMP_WARNINGS_AS_ERRORS` (OFF)

## License

MIT. See [LICENSE](LICENSE).
