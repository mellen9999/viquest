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

anywhere else with a c compiler and make: another linux, a phone with termux, a mac, a bsd.

```sh
git clone https://github.com/mellen9999/viquest
cd viquest
make install     # builds it and puts `viquest` in ~/.local/bin
viquest
```

`make install PREFIX=/somewhere` puts it somewhere else, and `make uninstall` takes it away. on a bsd, `make` is `gmake`. it is played on linux (glibc and musl) and on termux. a mac or a bsd compiles it clean, and nobody has played it there.

## the first minute

- enter starts. you are `@`, in a hut. `h j k l` walk: left, down, up, right
- a chest sits up and to the right. walk onto it: the boots, and with them `w b e`
- `>` far to the east is the door. from the chest `www` gets there. by `l` it is some fifty keys
- lost? `K` says what you stand on, or gives a hint. `:keys` lists every key you hold, and `:map` shows where you are
- `:q` leaves, as it leaves vi. the game saves itself to `~/.local/state/viquest/save`, and enter goes on where you stopped

everything after that is taught inside.

## how it plays

- a monster is its word, and its hit points are its letters. `x` cuts one, `7x` cuts seven
- a boss grows a letter back with every key, and a boss in parts is one beast: only one stroke that takes all of it ends it
- a room that teaches a thing asks for it: its foes and locks give only to that item's stroke, its door, heart or void only to a hero that item carried, and the long way round is turned away at no cost and told what the room wants
- a stroke the room will not have is turned away whole: one that would cut a friend, or one part of a boss alone
- there is no clock: the world waits for your key. a foe beside you rears before it bites, and it cannot bite what stands on it. step on, then cut
- deeper down, doors listen to locks: text between two posts that has to read as the lock wants. you edit the room until it does
- a shade speaks when a walk or a kill cost you more keys than it had to, and names the shorter ones. it names only keys you hold
- `u` takes back your last change, and `:e!` winds the room back. die and you wake at the door of the place, with all you carry

## the items

each dungeon holds one, and five more lie in the land above. a gap you cannot cross yet opens when you come back with the item that crosses it.

| item | you can | first keys |
|---|---|---|
| hands, knife | walk and cut | `h j k l` `x X` |
| boots | dash thing to thing | `w b e` `ge` |
| tally | do many in one stroke | `3w` `5j` `7x` `ctrl-a` `ctrl-x` |
| rail | ride a row to its ends | `0 ^ $` `+ - _` `5\|` |
| hook | zip to a letter | `f t F T` `; ,` |
| ladder | reach top and bottom | `gg G` `H M L` |
| blade | cut with every move you own | `d` + any move, `dd` `D` |
| stride | leap from gap to gap | `{ }` `( )` `[[ ]]` |
| twin | leap between brackets | `%` `[(` `])` |
| quill | write | `i a I A` `o O` `c` + any move, `r ~ J` `R` `g~ gu gU` `>> <<` |
| lens | take a thing whole | `iw aw` `i( a(` `i" a"` `ip ap` after `d` `c` `y` |
| bottle | carry text with you | `y` + any move, `p P` `gp` `"a` |
| echo | take back and redo | `u U` `ctrl-r` `.` |
| lodestone | fly to a name | `/ ? n N` `* #` `gn` |
| chalk | fly back to a mark | `ma` `'a` `` `a `` `''` `ctrl-o` `ctrl-i` |
| lantern | cut what you light | `v V` `ctrl-v` `o` `gv` |
| reel | play strokes again | `qa` `@a` `@@` |
| crown | command whole rows | `:s/a/b/` `:g/a/d` `:norm` `:m` `:t` `:sort` `&` |

the tower at the end mixes them: between its door and the sky, every floor wants keys from more than one item.

## terminals

anything that reads a vt100's escape codes and is 60x20 or bigger: an emulator, the linux console, a real terminal on a serial line. where there is no colour (old glass, or `NO_COLOR=1`) marks say what the colours said: a foe is drawn in reverse, what is open or yours to take is underlined, and you are the terminal's own cursor. a vt100 or anything after it is drawn with its own line drawing set, so bare ground is a dot mid-cell and never looks like a full stop. `viquest --ascii` draws with plain ascii, for a screen that garbles the frame. `man viquest` has the rest.

## dev

```sh
make test      # the engine against vim's answers, every room's proof, the whole game replayed, fuzz
make smoke     # the real binary driven in tmux, the whole game typed in
make lint      # the rules the compiler does not check
make golden    # ask vim again
VIQUEST_SEED=7 make golden   # ask vim cases it was never asked, and hold the engine to them
VIQUEST_ASK=cases.txt make golden   # ask vim the cases in a file: its answers, and where the engine's differ
tools/shrink.sh 'CASE'       # a case the two answer differently, made as short as it will go
make static    # one static binary at ./viquest
```

`CC`, `CFLAGS` and `LDFLAGS` are taken as given. with none, a build is hardened where the compiler knows how: checked copies, a guarded stack, full relro.

`src/core` is the whole game with no io: keys in, a 60x20 grid of glyphs out. `src/tty` is the terminal. `data/*.scr` are the rooms: a map and, under it, a tag layer saying what each cell is. the head of `data/10-start.scr` explains every line a room can have, and every script in `tools/` says at its head what it does. to try a room by hand there is `build/debug/viquest-test play`, `solve`, `beam` and `run`: run one bare and it says what it wants.
