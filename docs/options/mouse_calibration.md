Summary: Pointer Moves Like the One of the Computer
Type: Boolean
Default: 0
Example: 1
Since: 3.3.0

The pointer of the Amiga moves as far on the screen as the pointer of the
computer would for the same movement of the mouse: the pointer speed and
acceleration set in the computer are used, and the size of the picture on the
screen is taken into account.

How far a game moves its pointer for one step of the mouse is measured while
the mouse moves. This needs a pointer that is hardware sprite 0, like the one
of Workbench and of most games. With other games one low resolution pixel per
step is assumed. The log shows the measured values.

This is for games with a pointer. In games that turn or steer with the mouse
it only changes the speed.

[mouse_speed] still applies: 100 is the speed of the computer's pointer.
In net play each player uses their own setting.
