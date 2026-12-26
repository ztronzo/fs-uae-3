Summary: Take the Mode of Port 1 from the Game's Memory
Type: String
Default:
Example: $138C b 0=joystick 1=joystick 2=cd32
Since: 3.3.0

For games with a controller setting of their own: the mode of the port follows
that setting. An address in the Amiga's memory, its size (b, w or l) and the
modes for its values (joystick, cd32 or mouse).

The memory is read once per frame, which takes no Amiga time. The mode changes
when the value has been the same for 25 frames, and only when the port is in
one of the modes named. Another mode can still be chosen in the menu.

In net play, every player must have the same line, so put it in the game's
configuration.
