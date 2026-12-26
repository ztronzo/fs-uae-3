Default: 0
Example: 1
Type: boolean

In order to be able to use F12+D to enter the (console) debugger, you need
to have set this option first. This is to avoid people getting accidentally
stuck in debugger mode.

On Windows, the debugger opens in a window of its own (from FS-UAE 3.3.0). On
other systems, this only works if you run FS-UAE from a terminal.

The emulation stands still until you continue it: g continues, x also closes
the window. F12+D or Shift+F12 in the debugger's window on Windows does the same as g. On Windows, the game gets the focus back then. Do that before you close FS-UAE too. h lists all commands. The debugger is not available in net play.
