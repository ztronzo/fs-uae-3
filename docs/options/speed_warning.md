Summary: Warn When the Computer Is Too Slow
Type: Boolean
Default: 1
Example: 0
Since: 3.3.0

Shows a message when the computer needs more time for a frame than there is,
for three seconds in a row: "This PC is too slow for this game (41 of 50 fps)".
At most once per minute.

In net play the time spent waiting for the server is not counted, so a slow
connection does not give this message.

See: [cpu_throttle_auto]
