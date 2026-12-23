# Simulator scenarios

**These are not frames from a real PSU.** `values` frames are encoded with the
current `libpsu` layout (hypothesis A, `docs/PROTOCOL_AI1600T.md`), so they check
the behaviour of psud, the API and the GUI, not the decoder.

File format and usage: `docs/TESTING.md`.

| File | Content |
|---|---|
| `idle.txt` | steady idle, no errors |
| `load-ramp.txt` | load going up and down |
| `disconnect-10s.txt` | PSU unplugged for 10 s, then back |
| `timeouts.txt` | 3 timeouts in a row (reconnect after 1, 2, 4 s) |
| `bad-frame-every-10.txt` | every tenth frame has a wrong echo |
| `out-of-range.txt` | physically impossible values and warnings (quality flags) |
| `late-response.txt` | late response after a timeout (`--usb-drain --usb-retry`) |
| `nak.txt` | NAK response |
| `events-disconnect-30s.txt` | 30 s disconnect for event tests |
| `events-threshold.txt` | temperature threshold and an invalid reading |
