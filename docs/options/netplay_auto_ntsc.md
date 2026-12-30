Summary: Tell Net Play Server About PAL and NTSC
Type: Boolean
Default: 1
Since: 3.3.0

When the Amiga switches between PAL and NTSC during a net play game, send the
chat command !NTSC or !PAL to the server, so that it changes its speed to 60
or 50 frames per second. Only useful with a server which knows them.

The command is written as !nTsC or !pAl, so that a server can tell it from one
typed by a player, and keep a speed the player has set (!fps 45).
