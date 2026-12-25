Description: Load state by number
Default: 
Example: 5
Type: integer
Range: 0 - 9
Since: 2.3.12

Loads a save state identified by the save state slot number (1..9) when FS-UAE
starts. If the state does not exist, a warning is shown and nothing else will
happen.

Number 0 (Saved State 0.uss, from FS-UAE 3.3.0) is for front-ends: the player
cannot save to it from the menu, so a state can be put there without
overwriting a state of the player.
