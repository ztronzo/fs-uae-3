Summary: Speed of Warp Mode in Net Play
Type: Integer
Default: 200
Range: 0 - 1000
Example: 500
Since: 3.3.0

In net play the server decides how fast the game runs. When warp mode is
switched on, the server is asked for this many frames per second (the chat
command !FPS), and for the normal speed when it is switched off (!PAL or
!NTSC). The slowest computer and connection decide how much of it is reached.
0 = the server is not asked. Only useful with a server which knows the commands.
