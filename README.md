# viquest

a dungeon made of text. you are the cursor, and you walk and fight with real vi keys. every key you press, the world moves once, so `3w` beats `www`.

```
┌ the rat field ────────────────────────────────────── ♥♥♥ ┐
│ hjkl x wbe                                               │
├──────────────────────────────────────────────────────────┤
│··························································│
│···················r····················stone·············│
│··························································│
 <··@········log·····························bush·········> 
│··························································│
│········reed···············r······························│
│··························································│
├─────────────────────────────────────────┬────────────────┤
│                                         │  ─@─           │
│                                         │                │
│                                         │                │
│                                         │                │
│                                         │                │
│ these red things bite. one beside you   │                │
│ rears, then bites. step onto it, then   │                │
│ x. the way on opens when they are dead. │                │
└ NORMAL ──────────────── K hint · :keys · :map · :e! · :q ┘
```

twelve dungeons and a tower. each dungeon holds one item, and an item is a set of vi keys: you walk in with `h j k l` and you leave typing `:g/rat/d`. the keys do exactly what they do in vim. the engine is checked against real vim's answers on every test run.

## install

arch:

```sh
paru -S viquest
```

any linux on x86_64, one file, nothing to build:

```sh
curl -fLO https://github.com/mellen9999/viquest/releases/latest/download/viquest-x86_64-linux
chmod +x viquest-x86_64-linux
./viquest-x86_64-linux
```

anywhere else: another linux, a phone with termux, a mac, a bsd. needs a c compiler and make, nothing else:

```sh
git clone https://github.com/mellen9999/viquest
cd viquest
make install     # builds it and puts `viquest` in ~/.local/bin
viquest
```

if the shell then says it cannot find `viquest`, `~/.local/bin` is not on your PATH: `make install` says so, and `~/.local/bin/viquest` runs it. `make install PREFIX=/somewhere` puts it somewhere else, and `make uninstall` takes it away. on a bsd, `make` is `gmake`. it is built and played on linux (glibc and musl) and on termux. a mac or a bsd should build it as it is, and nobody has checked yet.

the terminal has to be 60x20 or bigger. from a phone: ssh to the machine, then `viquest`.

## the first minute

- enter starts. you are `@`, in a hut. `h j k l` walk: left, down, up, right
- a chest sits up and to the right. walk onto it: the boots, and with them `w b e`
- `>` far to the east is the door. from the chest `www` gets there. by `l` it is some fifty keys
- lost? `K` says what you stand on, or gives a hint. `:keys` lists every key you hold
- `:q` leaves, as it leaves vi. the game saves itself, and enter goes on where you stopped

## the road

the surface (three dungeons, four finds along the road), then under it the scriptorium, the lens, the cellar and the hollow, where you write, take things whole, carry text, and take back what you did, under those the lode, where you fly to a thing by its name, then up and out over the pass, where you chalk a letter on a spot and fly back to it, down the far side into the gloam, where nothing is cut that you have not lit first, under it the mill, where you keep what you type and play it back, under that the court, where one line commands whole rows, and over it all the tower, where every floor wants keys from more than one item and the blot waits at the top. every place is laid out on a grid, room beside room, with a map: the surface, all twelve dungeons and the tower, each with side rooms, a sigil to find and a door it opens.

## the items

| item | keys |
|---|---|
| hands, knife | `h j k l`, space and backspace, `x X` |
| boots | `w b e` `ge gE` |
| tally | a number first: `3w` `5j` `7x`, and `ctrl-a` `ctrl-x` count the number you stand on up or down (`g ctrl-a` over a selection: more on every row) |
| rail | `0 ^ $` `+ - _ g_` enter, `5\|` |
| hook | `f t F T ; ,` |
| ladder | `gg G` `H M L` |
| blade | `d` + any move, `dd`, `D` |
| stride | `{ }` paragraphs, `( )` sentences, `[[ ]] [] ][` sections |
| twin | `%`, `[( [{ ]) ]}` out to the bracket you are in |
| quill | `i a I A` `o O` `c C s S` `R` `gI` `r ~ J gJ`, `g~ gu gU g?` + any move, `>> <<` and `>` `<` + any move to push rows right or pull them left. while writing, `ctrl-w` cuts back a word, `ctrl-u` the row, `ctrl-t` `ctrl-d` push or pull its indent, tab writes blanks to the next eighth column, and `ctrl-v` then a number writes the letter of that number (`ctrl-v 065`, `ctrl-v x41`, `ctrl-v u0041` are all `A`) |
| lens | after `d` or `c`: `iw aw` `i( a(` `i[ a[` `i{ a{` `i< a<` `i" a"` `i' a'` `ip ap` `is as` |
| bottle | `y` + any move, `yy Y`, `p P`, `gp gP` to stand past it, and the registers: `"a` `"0` `"1`, `":` the last `:` line, `"/` the last pattern, `".` what you wrote last, and while writing `ctrl-r a` pours `a` in and `ctrl-a` writes what you wrote last again |
| echo | `.` `u` `ctrl-r`, and `U` puts back the row you last changed |
| lodestone | `/` `?` + a name and enter, `n N`, `* # g* g#`, `gn gN` |
| chalk | `ma` marks a spot, `'a` and `` `a `` fly back to it, `''` and ` `` ` to where the last leap began, `mA` for a mark that lasts, `'[ '] '< '> '^` and `gi`, `ctrl-o` back along the leaps you made and `ctrl-i` (tab) on again |
| lantern | `v` lights from where you stand, `V` whole rows, `ctrl-v` a block, then any move, object or stroke: `d c y p P x r ~ J > <` (`3>` pushes three times), `I` `A` to write down every row, `o` swaps the ends (`O` the corners), `gv` lights the last one again, a count before `v` lights as much as last time again |
| reel | `qa` keeps every key you type in `a` until `q`, `@a` plays them back as one stroke, `3@a` three times, `@@` the last again, `@.` plays what you wrote last. words yanked into a register play as keys too |
| crown | `:` opens vim's line: `:s/a/b/` writes b for a on your row (`g` after: every a, `i`: A too, `\1` in b: what a group in a took), `&` again, `g&` on every row, `:3` goes to row 3, a range like `:2,5` or `:%` reaches rows, `:g/a/d` cuts every row with a in it, `:g/a/norm keys` types keys on each, `:d :y :m :t :j :pu :k :> :<`, `:sort` (`n` by number, `u` once each, `!` backwards), `:u :red`, `@:` the last line again |

## how it works

- you are `@`. red things are foes. `~` is the void: land on it and you fall back to the door. it never moves, whatever you cut or write. green `>` `<` `^` `v` are doors
- a monster is its word and its hit points are its letters. `x` cuts one. a number first cuts that many: `7x`
- one standing next to you blinks before it bites. step onto it and `x`. keep moving and nothing can bite you
- underlined ones spit down their row if you stay in sight. purple ones grow cut letters back, so cut them whole
- yellow `o` is a lamp on a ring. only `f` and its letter can land on one. a sealed door wants them all lit
- under the land, doors listen to locks. a lock is two yellow posts, `[like this]`, and the text between them has to read as the lock wants. stand in one and it tells you. green means it reads true. cut a post and the lock is lost: `:e!`
- what you cut or copy waits in a bottle (a register), and `p` pours it out as plain text: the letters, never the monster, door or heart they were
- `u` takes back your last change and what it brings back lives again, but a door that has opened stays open, and a kill made twice gives no flow
- writing is not walking: nothing you pass in insert mode is landed on, and the world still moves once per key. what you write is plain text. it stops a spitter's sight like any other
- `/` and a name, then enter, flies to the next place that name stands, and `?` looks back the other way. `n` flies on to the next, `N` to the one before, and `*` and `#` do it for the word you stand on (`g*` `g#` find it inside longer words too). `gn` lights up the next place it stands, `gN` the one before, and `cgn` changes it so `.` changes the next. the name is a pattern as vi reads one: `.` `*` `^` `$` `[a-z]` `\<` and their kin, `\(` `\)` groups, `\|` for either, `\{2,3}` counts, `\1` for what a group took, `\zs` `\ze` where the find begins and ends, `\c` for either case. after a closing `/`, `e` lands on the end of what it finds, `+1` on the row below, `s-1` a letter before it, and `n` keeps that. a sign the lodestone does not read, it says so
- a green underlined word is a door that answers only to its name: fly to it with any of those keys and it opens. walk onto it and it does not stir
- `ma` chalks the letter a on the spot you stand on. `` `a `` flies back to that spot, `'a` to the head of its row, and after any leap ` `` ` and `''` fly back to where it began. a small letter is rubbed out when you leave the room. a big one lasts: `` `A `` flies back to it from any room, and `:marks` lists them
- some marks chalk themselves: `` `[ `` and `` `] `` fly to where your last change or copy began and ended, `` `< `` and `` `> `` to the ends of the last light, `` `^ `` to where you last stopped writing, and `gi` starts writing there again
- a yellow `Y` is a beacon. it lights only for one who flies to it by a mark, and some burn only a few keys: light them all before the first dies. what lies in a beacon's room is held fast until they all burn. twin beacons stand in two rooms, and only a big letter is fast enough to light both
- `v` lights the cell you stand on, and every move spreads the light from there. `V` lights whole rows. the next stroke works on all that is lit, and `.` does it again over as much. nothing you pass while the light is out is landed on, until it closes
- in the gloam there is no light but yours: a foe there is a blue shape, and only a stroke over a selection cuts it. any other cut finds nothing
- `@a` is one stroke of the world, however many keys it plays: foes that lash back when cut one by one fall together
- a line after `:` is one stroke of the world too, however many rows it reaches, and the world waits while you type it. it cuts only what it names: what stands between stays
- `v`, `V` or `ctrl-v` between a stroke and its move makes the move go by the letter, by whole rows, or as a block: `dvj` cuts from here to the same spot a row down, and `d ctrl-v j` cuts this column off two rows
- `r` then enter over a block breaks each of its rows there. over `v` or `V` it is not here: ask and the game says so
- each dungeon holds one item, and an item is a set of vi keys. gaps you cannot cross yet open up when you come back with it
- rooms sit on a grid: a door in the east wall leads to the room to the east. the corner of the screen maps the rooms you have seen, and `:map` shows it whole. a chart, once found, draws in the rest: every room, and the chest and the heart still waiting. `>` is a room with a way out: a stair, or a door into another place
- a yellow door wants a sigil. one lies somewhere in the same dungeon. it opens one door, and that door stays open
- a yellow `:` in a wall is a crack. the blade brings it down: cut that cell out, or cut all the way to it. `D` reaches the east wall
- a room is not always done when it looks done. a beast can come back in another shape, and a floor can wake when you take what lies on it. the doors stay sealed until the last of it, and `u` does not reach back past a change of shape
- a room's walls hold: cut or write what you like, it stays 58 by 7 and its doors stay in its walls
- the shade speaks in cyan when a walk or a kill cost you two keys more than it had to, and names the shorter keys. it only names what you hold, and only what it has tried. play well and it says nothing
- die and you wake at the door of the place with three hearts. what you carry stays
- no colour? on a terminal that has none (a vt100 up to a vt520, a wyse 520, or anything with `NO_COLOR=1`) the same things are said in marks: a foe is drawn in reverse, what is open, lit, true or yours to take is underlined, and you are the terminal's own cursor. old glass gets a plain ascii frame, and a serial line keeps its own speed, parity and xon/xoff. a terminal with no `esc [` codes (a vt52, a wyse 60 in its own mode) cannot draw it and is told so: set it to a vt100 mode
- `K` what you stand on, or a hint · `:h` the hint · `:keys` every key you hold · `:e!` wind the room back · `:q` or `ZZ` quit
- it saves itself as you go, to `~/.local/state/viquest/save` (or `$XDG_STATE_HOME/viquest/save`). run it twice on one save and the game that finds the other has saved since says so and stops saving: neither wipes out what the other did

## dev

```sh
make test      # engine vs vim's answers, room proofs, gate, grid and rule checks, full replay, saves, fuzz (every hint the shade gives is replayed)
make smoke     # drives the real binary in tmux: sizes, terminals, the save file, the whole game typed in
               # (make test also plays the terminals tmux cannot be: latin-1, 8-bit keys, one that never answers)
               # and reads every DEC and wyse terminal name the terminfo database has (test/terms.txt)
make lint      # core stays pure, ansi 0-7 only, data is ascii
make golden    # re-ask vim: nvim here, or VIQUEST_NVIM (tools/oracle.Dockerfile), or a machine named in VIQUEST_ORACLE
make terms     # record the terminfo database's word on those terminals again (needs ncurses)
make static    # one static binary at ./viquest
tools/release.sh 1.2.3   # prove the tree, build the static binary, tag, push, publish the release
tools/aur.sh             # after a release: point the arch package at it. `tools/aur.sh push` publishes it
viquest --selfcheck                              # replay the whole game, no terminal needed
build/debug/viquest-test play stair5 2wx trace   # watch a room after some keys (picture: the screen as drawn, +stair5: hold every item)
build/debug/viquest-test solve stair4 kw234 12   # shortest clean way through a room, by full search
build/debug/viquest-test beam stair2 hjklxwbe    # a clean way through a room too alive for the full search
build/debug/viquest-test run 120 trace           # the first 120 keys of the replay, screen by screen
build/debug/viquest-test fuzz 3000000 7          # a longer soak of random keys, seed 7
```

`src/core` is the whole game with no io: keys in, a 60x20 grid of glyphs out. `src/tty` is the terminal. `data/*.scr` are the screens: a map and, under it, a tag layer saying what each cell is. the head of `data/10-start.scr` explains every line a screen can have.
