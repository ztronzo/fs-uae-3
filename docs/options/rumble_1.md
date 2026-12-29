Summary: Rumble when Something Happens in the Game
Type: String
Default:
Example: watch $7AC9 b dec vib 50 50 250
Since: 3.3.0

rumble_1 to rumble_64: the controller rumbles when a value in the memory of the
Amiga changes, or when the game executes an instruction. For example

    rumble_1 = find $76F0 5328 0001
    rumble_2 = watch $7AC9 b dec vib 50 50 250
    rumble_3 = opcode $74C0 49F8 015C 522C 0001 vib 40 40 200

find is an address and the bytes there while the game runs, such as a part of
its code. With more than one find line, one of them is enough.

watch is an address and its size (b, w or l), and when to rumble: dec, inc,
change, eq N, below N or above N. After vib come the strengths of the large and
the small motor in percent, and how long in milliseconds. With port N (0 to 3),
the controller in that port rumbles, otherwise the one in port 1, or in net play
the one of each player.

opcode is the address of an instruction and its bytes: the controller rumbles
when the game gets there. More bytes, of the instructions after it, make sure
that it is the right place. No find line is needed. With * instead of the
address it can be anywhere, for games which are not always loaded at the same
address. opcode lines do not work with the JIT compiler.

The memory is only read, so net play stays in sync.
