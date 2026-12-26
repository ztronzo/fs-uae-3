Description: FIXME
Default:
Range: -900.0 - 5000.0
Type: float

FIXME: describe what it does

In cycle-exact-mode, this option cannot be used and is locked to 0.0.

In approximate mode, this option can be used with the range -900.0 - 5000.0
to speed up or slown down the emulated CPU. In fastest-possible mode,
you can only use this option to slow down the emulation (-900.0 - 0).

When a throttle or JIT is used, the F12 menu has an item to change it in steps
of 1000 while the Amiga runs, from 0 to 200000. In net play it changes for
every player at the same time.

See: [cpu_idle]
