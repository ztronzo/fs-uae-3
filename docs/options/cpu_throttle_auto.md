Summary: Lower the CPU Throttle by Itself
Type: Boolean
Default: 0
Example: 1
Since: 3.3.0

When the computer is too slow for the game, [uae_cpu_throttle] is lowered in
steps of 400 until the game runs at full speed with a little to spare, or until
the throttle is under 1000. The steps are larger while the computer is far too
slow (2000, or 10000 when it runs at less than two thirds of the speed). When a
lower throttle does not help, the old value is set again.

In net play the throttle changes for every player at the same time, also when
only one of them uses this option: the slowest computer decides.

The value is not saved. It is shown at the end, for the configuration.
This does nothing without a throttle, or in cycle-exact mode.
