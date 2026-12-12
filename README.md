# viquest

a dungeon made of text. you are the cursor, and you walk and fight with real vi keys. every key you press, the world moves once, so `3w` beats `www`.

working title. this is the first slice: the surface, and dungeon 1 with its item, the boots (`w b e` and counts).

## play

```sh
make install     # builds it and puts `viquest` in ~/.local/bin
viquest
```

needs a c compiler and make, nothing else. the terminal has to be 60x20 or bigger.
from a phone: ssh to the machine, then `viquest`.

## how it works

- you are `@`. red things bite. `~` is the void: land on it and you fall back to the door. green `>` `<` `^` `v` are doors
- a monster is its word and its hit points are its letters. `x` cuts one. a number first cuts that many: `7x`
- one standing next to you blinks before it bites. step onto it and `x`. keep moving and nothing can bite you
- each dungeon holds one item, and an item is a set of vi keys. gaps you cannot cross yet open up when you come back with it
- every dungeon room has a par. match it for gold, beat it for a star
- `K` hint · `:e!` wind the room back · `:q` quit

the keys do exactly what they do in vim. the engine is checked against real vim's answers on every test run.

## dev

```sh
make test      # engine vs vim's answers, room proofs, gate checks, full replay, fuzz
make smoke     # drives the real binary in tmux at several sizes and terminals
make lint      # core stays pure, ansi 0-7 only, data is ascii
make golden    # re-ask vim (nvim here, or on $VIQUEST_ORACLE over ssh; default titan)
make static    # one static binary at ./viquest
viquest --selfcheck                              # replay the whole slice, no terminal needed
build/debug/viquest-test play stair5 2wx trace   # watch a room after some keys
build/debug/viquest-test solve stair4 lxw234 12  # shortest clean way through a room
```

`src/core` is the whole game with no io: keys in, a 60x20 grid of glyphs out. `src/tty` is the terminal. `data/*.scr` are the screens: a map and, under it, a tag layer saying what each cell is.
