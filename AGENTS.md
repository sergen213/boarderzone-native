# Working agreement

The goal and the project's rules are in [goal.md](goal.md).

- Other sessions share this machine: start builds, game runs, tests and other heavy commands through `cpu-slot` (in
  `~/.local/bin`; 18 slots for the machine, 6 per project): `cpu-slot -n 4 ninja -C build/x -j4`, `cpu-slot timeout 240 CMD`
  (time limit inside, so that waiting does not count), software rendering `LP_NUM_THREADS=2 cpu-slot -n 2 CMD`. Commands of a
  few seconds need no slot. `cpu-slot --status` shows who holds them.
