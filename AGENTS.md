# Instructions for AI coding assistants

MsiPsuSuite: Linux monitoring for the MSI MEG Ai1600T PSU (USB-HID `0db0:c9eb`).
Full guide: [`for-developers/LLM_INSTRUCTIONS.md`](for-developers/LLM_INSTRUCTIONS.md).
File map: [`for-developers/KEY_FILES.md`](for-developers/KEY_FILES.md).

## Hard rules

1. Send **only** the commands `FA 51` and `51 E0` to the PSU. Never add, guess or
   probe other commands, and never add fan or voltage control.
2. Only `psud` opens the USB device. Other code uses `http://127.0.0.1:9187`.
3. Do not change frame offsets without captured frames as evidence. The layout is
   a hypothesis; say so when you explain it.
4. Keep the API on `127.0.0.1`. Do not run `psud` as root.
5. Do not rename or retype `/api/v1` fields; only append.
6. Database migrations are additive. Nothing is deleted by default.
7. Only Arch Linux was tested. Do not claim that anything else works unless you
   ran it there.
8. Keep the notice that the project was created with the help of Claude Opus.

## Build and test (no PSU and no root needed)

```bash
make -C libpsu-psud -j"$(nproc)" all test
cmake -S msipsumonitor -B msipsumonitor/build -DCMAKE_BUILD_TYPE=Debug
cmake --build msipsumonitor/build -j"$(nproc)"
ctest --test-dir msipsumonitor/build --output-on-failure
make -C libpsu-psud test-integration      # about 4 minutes, simulator
sh scripts/make-manifest.sh && sh scripts/test-all.sh
```

## Style

C17 with `-Wall -Wextra -Werror -pedantic`; C++20; POSIX `sh`; English comments
and messages. Tests use `TEST_CHECK`, not `assert`. GUI texts need an English and
a Polish version. Update the matching file in `docs/` with every change of
behaviour.
