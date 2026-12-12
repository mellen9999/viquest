# viquest

a dungeon made of text. you are the cursor, and you walk and fight with real vi keys. every key you press, the world moves once, so `3w` beats `www`.

working title. written so far: the surface (three dungeons, four finds along the road), then under it the scriptorium, the lens, the cellar and the hollow, where you write, take things whole, carry text, and take back what you did.

| item | keys |
|---|---|
| hands, knife | `h j k l` `x X` |
| boots | `w b e` and counts |
| rail | `0 ^ $` |
| hook | `f t F T ; ,` |
| ladder | `gg G` |
| blade | `d` + any move, `dd`, `D` |
| stride | `{ }` |
| twin | `%` |
| quill | `i a I A` `o O` `c C s S` `r ~ J` |
| lens | after `d` or `c`: `iw aw` `i( a(` `i[ a[` `i{ a{` `i< a<` `i" a"` `i' a'` `ip ap` |
| bottle | `y` + any move, `yy Y`, `p P`, and the registers: `"a` `"0` `"1` |
| echo | `.` `u` `^R` |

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
- underlined ones spit down their row if you stay in sight. purple ones grow cut letters back, so cut them whole
- yellow `o` is a lamp on a ring. only `f` and its letter can land on one. a sealed door wants them all lit
- under the land, doors listen to locks. a lock is two yellow posts, `[like this]`, and the text between them has to read as the lock wants. stand in one and it tells you. green means it reads true. cut a post and the lock is lost: `:e!`
- what you cut or copy waits in a bottle (a register), and `p` pours it out as plain text: the letters, never the monster, door or heart they were
- `u` takes back your last change and what it brings back lives again, but a door that has opened stays open, and a kill made twice gives no flow
- writing is not walking: nothing you pass in insert mode is landed on, and the world still moves once per key. what you write is plain text. it stops a spitter's sight like any other
- each dungeon holds one item, and an item is a set of vi keys. gaps you cannot cross yet open up when you come back with it
- every room has a par. match it for gold, beat it for a star. below the land the pars are the best routes found by hand, so stars are there to be had
- die and you wake at the door of the place with three hearts. what you carry stays
- `K` what you stand on, or a hint · `:h` the hint · `:keys` every key you hold · `:e!` wind the room back · `:q` quit
- it saves itself as you go, to `~/.local/state/viquest/save` (or `$XDG_STATE_HOME/viquest/save`)

the keys do exactly what they do in vim. the engine is checked against real vim's answers on every test run.

## on a small vi

the game answers as vim. a small vi, like the busybox one on a rescue disk, a router or in a container, leaves some of these keys out. the item cards and `:keys` say which, and this is the way round. each row was typed into busybox vi:

| vim | small vi |
|---|---|
| `ciw` | `bcw` from inside the word, `cw` on its first letter |
| `diw` `daw` | `bde` `bdw` |
| `ci(` `di(` `da(` | `F(lct)` `F(ldt)` `F(d%` |
| `ci"` | `F"lct"` |
| `dap` | `{d}` |
| `^R` | no redo. `.` does the last change again |
| `"0p` | copy into a named bottle first: `"ayy`, later `"ap` |
| `S` | `cc` |

text objects, `^R` and `"0` are vim's own. `S` and `"1` to `"9` are old vi that busybox leaves out.

## dev

```sh
make test      # engine vs vim's answers, room proofs, gate and rule checks, full replay, save round trip, fuzz
make smoke     # drives the real binary in tmux: sizes, terminals, the save file, the whole game typed in
make lint      # core stays pure, ansi 0-7 only, data is ascii
make golden    # re-ask vim (nvim here, or on $VIQUEST_ORACLE over ssh; default titan)
make static    # one static binary at ./viquest
viquest --selfcheck                              # replay the whole game, no terminal needed
build/debug/viquest-test play stair5 2wx trace   # watch a room after some keys (picture: the screen as drawn)
build/debug/viquest-test solve stair4 lxw234 12  # shortest clean way through a room
build/debug/viquest-test run 120 trace           # the first 120 keys of the replay, screen by screen
build/debug/viquest-test fuzz 3000000 7          # a longer soak of random keys, seed 7
```

`src/core` is the whole game with no io: keys in, a 60x20 grid of glyphs out. `src/tty` is the terminal. `data/*.scr` are the screens: a map and, under it, a tag layer saying what each cell is.
