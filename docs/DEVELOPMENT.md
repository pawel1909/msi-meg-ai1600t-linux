# Development

| Component | Standard |
|---|---|
| `libpsu-psud` | C17, `-Wall -Wextra -Werror -pedantic`, plain Makefile |
| `msipsumonitor` | C++20, CMake |
| widget | QML/JavaScript, Plasma 6 |
| scripts | POSIX `sh` |

```bash
make -C libpsu-psud all test
make -C libpsu-psud check-asan
cmake -S msipsumonitor -B msipsumonitor/build -DCMAKE_BUILD_TYPE=Debug
cmake --build msipsumonitor/build -j"$(nproc)"
ctest --test-dir msipsumonitor/build --output-on-failure
```

Before a pull request run `sh scripts/make-manifest.sh` and
`sh scripts/test-all.sh`.

## Rules worth keeping

**USB.** Change frame offsets only on the evidence of captured frames
([PROTOCOL_AI1600T.md](PROTOCOL_AI1600T.md)). Do not add commands that write to
the PSU. A new model needs its own VID/PID, limits and notes on compatibility.

**Database.** A schema change is a new, additive step in `src/db_migrate.c` with
a test. Samples, energy and aggregates are written in one transaction. The main
thread is the only writer, except for `sessions`. Long work is done in portions
through `run_maintenance()`. Anything that deletes data is off by default and
has a preview. Do not compute energy as average power × time when there are gaps.

**API.** Never rename or retype a field in `/api/v1`; append new ones. A new
endpoint goes to its own `src/api_*.c`, has strict parameter limits, prepared
statements, a test, a bump of `PSUD_API_REVISION` and an entry in
[HTTP_API.md](HTTP_API.md). Unbounded responses use `http_stream_t`.

**GUI.** No blocking calls in the render loop. Validate JSON before publishing it.
Every text needs an English and a Polish version. Use stable ImGui ids (`##id`).

**Widget.** Keep logic in the `.js` files, bump the version in `metadata.json`
and test after a fresh login.

**Fan control** is deliberately absent. It would need a known write protocol,
hardware limits, authentication and a safe fallback, and must not be added as an
ordinary endpoint.
