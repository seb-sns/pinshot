# Focused checks

- For Linux edits, run `/usr/bin/python3 -m unittest -v` with a GTK display. Check
  the skip count. Synthetic tests cover rendering and copy without live capture.
- For Windows edits on Linux, reuse an existing MinGW toolchain and run
  `./scripts/check-windows`. Add `--smoke` to test interaction and clipboard
  changes on an isolated Wine display. The native smoke binary replaces the
  clipboard on whichever desktop it runs on.
- Keep build outputs between iterations. Package a ZIP only for distribution.
