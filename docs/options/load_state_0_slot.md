Description: Number for which saved state 0 is loaded
Default: 0
Example: 3
Type: integer
Range: 0 - 9
Since: 3.3.0

For front-ends, with [load_state](load_state.md) = 0 in net play. The game
starts from Saved State 0.uss, which everyone was given, but the host has that
state as (for example) number 3. With load_state_0_slot = 3, loading number 3
loads state 0 instead, so that every player gets the same state. This ends when
number 3 is saved during the game: from then on, everyone has the same one.
