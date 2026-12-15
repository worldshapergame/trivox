TRIVOX COMMAND LANGUAGE REFERENCE

This is the whole command language of Trivox: lessons to learn it from, then a reference of every command, rule,
texture, shape and mix. The game carries this text inside itself, byte for byte, and its Tutorials tab (pause menu)
shows it with pictures. The lines of code blocks marked cmd are commands exactly as they are typed. A line `![...]`
is a picture the Tutorials tab draws: `![scene: LINE]` shows what LINE builds when it runs, `![scene: SETUP => LINE]`
shows before and after LINE, `![blocks: A; B]` shows the blocks some names make, `![diagram: NAME]` is a drawing.

# Commands

## Getting started

Commands are sentences typed in the chat. On a PC press `/` (the chat opens with the `/` already typed) or T; on a
phone tap the chat button and start the line with `/`. A line that starts with `/` is a command; any other line is
said to everyone. Inside a command block the `/` may be left out.

A command starts with what to do, then what to do it to, then phrases that say how, in any order. `there` is the
block you look at and `me` is you:

![scene: fill from there + 2 west to there + 2 east + 4 up with stone bricks]

```cmd
fill from there + 2 west to there + 2 east + 4 up with stone bricks
place ice under me
delete ice
give glass to me
```

A block is named by what it is made of (its texture) and its shape (its model). Without a shape it is a cube, so
`stone` is a stone cube and `oak stairs` is stairs of oak planks. Two textures can be mixed in one block:

![blocks: stone; oak stairs facing north; stone and moss veins 30%; glass pane]

Shapes are commands too. Without `at` a shape stands on the block you look at, and without a block it is made of
what you hold:

![scene: sphere of stone radius 4]

```cmd
sphere of stone radius 4
cylinder of oak planks radius 3 height 8 hollow
```

Every command that changes blocks can be undone. `/help` lists the commands, `/help fill` explains one, and
`/tutorial` (or `/tutorial fill`) opens these lessons at the right place:

![scene: box of stone 5 by 3 by 5 => delete stone within 2 of there]

```cmd
undo
redo
help fill
tutorial places and areas
```

## How a line is read

A line is one or more statements. `;`, `then` or a new line separates them, and each one runs after the one before
has finished, so a line can grow as long as you like:

![scene: place stone at there + 1 up; place oak stairs facing south at there + 2 up; place lantern at there + 3 up]

```cmd
place stone at there + 1 up; place oak stairs facing south at there + 2 up; place lantern at there + 3 up
fill from there to there + 3 up with stone then say done
```

The rules of a statement:

- Words are not case sensitive, and `_`, `-` and spaces are the same inside names: `oak_planks`, `Oak-Planks` and
  `oak planks` are one texture. Plurals work (`delete lanterns`).
- The words right after the command are what it acts on (`delete ice`); every other phrase starts with its keyword
  (`with`, `at`, `from`, `to`, `in`, `radius`...). Phrases come in any order: `fill with stone from A to B` is
  `fill from A to B with stone`.
- `the`, `a`, `an` and `please` are skipped: `please place a lantern on there`.
- Flags are single words that switch something on: `hollow`, `force`, `skip air`.
- `{ ... }` holds commands inside a command (a loop, a definition, a command block's commands). Groups nest with no
  escaping: `repeat 2 times { repeat 3 times { say hi } }`.
- `"..."` is text; `\"` is a quote inside it and `\\` a backslash.
- `#` starts a comment: the rest of the line is not read.
- `$name` is a variable, `@name` a player, and a number can be a sum: `$h + 1`, `(2 * $r) + 1`, `sqrt(16)`,
  `random(1, 6)`, `there.y`, `count of ice within 10`.
- Mistakes are shown as you type, on the word itself, with a fix when one is near: `fil` suggests `fill`, `stne`
  suggests `stone`, and the rest of the line still reads.

The grammar, written the way programmers write grammars (EBNF; `[ ]` may be left out, `{ }` repeats, `|` or):

```
line       = statement { ( ";" | "then" | newline ) statement } ;
statement  = [ "/" ] command [ object ] { phrase | flag } [ comment ] ;
command    = name of a command | one of its other names | a name the world defined ;
object     = value ;                          (* what it acts on: the words right after the command *)
phrase     = keyword value ;                  (* any order; a keyword sometimes may be left out *)
flag       = word { word } ;                  (* hollow, force, skip air ... *)
value      = number | place | area | block | what | players | time | angle | text | group | condition ;
group      = "{" line "}" ;
text       = '"' { character } '"' | words to the end of the statement ;
comment    = "#" { character } ;

number     = sum [ unit ] ;
sum        = product { ( "+" | "-" ) product } ;
product    = power { ( "*" | "/" | "%" ) power } ;
power      = atom [ "^" power ] ;
atom       = digits [ "." digits ] | "$" name | "(" sum ")" | function "(" sum { "," sum } ")"
           | place "." ( "x" | "y" | "z" ) | "count of" what [ area ] | "distance from" place "to" place
           | "time" | "day" | "pi" ;
unit       = "m" | "metres" | "c" | "chunks" | "deg" | "°" | "rad" | "turns" | "%" | "s" | "ms" | "min" | "h" | "ticks" ;

place      = coords | "here" | "there" | "me" | "player" | "@" name | "self" | "spawn" | "origin" | "$" name
           | number direction "of" place | place ( "+" | "-" ) number direction { ( "+" | "-" ) number direction }
           | ( "under" | "above" | "on" | "below" | "beside" | "in front of" | "behind" ) place
           | ( "center" | "top" | "bottom" | "corner 1" | "corner 2" ) "of" area
           | [ "nearest" | "all" | "every" ] what ;
coords     = coord coord coord ;
coord      = number | "~" [ number ] | "^" [ number ] ;
direction  = "north" | "south" | "east" | "west" | "up" | "down" | "forward" | "back" | "left" | "right" ;

area       = "from" place "to" place | "selection" | "around" place [ "radius" number ]
           | "within" number [ "of" place ] | shape "of radius" number [ "height" number ] "at" place
           | "chunk at" place | "column at" place | "connected" what "at" place | "structure at" place
           | "all" what "within" number | area "and" area | area "except" area | area "inside" area ;

block      = [ texture [ "and" texture mix [ number "%" ] { parameter number } ] ] [ model ]
             { orientation | change } [ "+" block ] | share { "," share } | "air" ;
share      = number "%" block ;
orientation = "facing" direction | "upside down" | "on its side" | "hanging" | "rot" number ;
change     = "turned" angle [ "around" axis ] | "tilted" angle | "rolled" angle | "mirrored" axis
           | "sized" number | "offset" number direction ;
what       = [ "not" ] kind { ( "or" | "," ) kind } ;
kind       = texture [ model ] | model | "air" | "solid" | "liquid" | "glowing" | "powder" | "explosive"
           | "turned" | "mixed" | "layered" | "command blocks" | "anything" ;
players    = "me" | "player" | "@" name | "everyone" | "others" | "nearest player" [ "to" place ]
           | "players within" number [ "of" place ] ;
condition  = test { ( "and" | "or" ) test } ;
test       = [ "not" ] ( number compare number | place "is" what | "there is" what place
           | players "is" ( "flying" | "crouching" | "within" number "of" place ) | "time is" ( "day" | "night" ) ) ;
compare    = "<" | ">" | "<=" | ">=" | "=" | "==" | "!=" | "is" | "is not" | "is more than" | "is less than" ;
```

## Places and areas

Numbers are blocks. A block is a third of a metre; you are 6 blocks tall. `5m` is 15 blocks and `2c` is two chunks
(64 blocks):

![diagram: units]

North is -z (the way you look when the compass says N), east is +x and up is +y. The F3 screen shows where you are
in blocks and which way you look:

![diagram: directions]

A place is one block:

- `0 40 0` is x, y and z. `~ ~ ~` counts from where you stand along the world's directions (`~2 ~ ~-3` is 2 east
  and 3 north of you); `^ ^ ^3` counts from where you look (left, up, forward: `^ ^ ^3` is 3 blocks ahead).
- `here` is where you stand, `there` the block you look at (a block you tapped in Tweak mode on a phone), `me`,
  `player` or `@bob` someone's feet, `self` a command block itself, `spawn` where players start.
- `5 above there`, `3 north of me`, `there + 2 up`, `under me`, `on there`, `beside there`, `in front of me`.
- `center of selection`, `top of selection`, `corner 1 of selection`.
- A kind of block is the nearest one of it: `tp me to nearest gold`.

![diagram: relative]

![scene: place gold at there + 3 up; place stone at 3 east of there; place oak planks at there + 2 north + 1 up]

```cmd
place gold at there + 3 up
place stone at 3 east of there
place lantern on there
tp me to there + 10 up
place glass at ~ ~-1 ~
place stone at ^ ^ ^4
tp me to nearest gold
please place a lantern on there
place stone at 3 forward of me
```

An area is many blocks. The tutorials outline each area in its own colour, the same colour the line over its words
has while you type, and the world shows it the same way before you send the line:

![scene: fill from there + 3 west + 3 north to there + 3 east + 3 south with oak planks]

```cmd
fill from there + 3 west + 3 north to there + 3 east + 3 south with oak planks
fill from 0 40 0 to 10 45 10 with stone
fill around me radius 6 with glass replacing air
delete all glass within 30
```

- `from A to B`: the box between two places (both included).
- `selection`: the box you selected (`select`, `pos1`, `pos2`, or Tweak mode); it is drawn in the world with its size.
- `around A radius R` and `within R of A`: a ball of blocks around a place.
- `sphere of radius R at A`, `cylinder of radius R height H at A`, `box`...: shapes as areas.
- `chunk at A`, `column at A`: a whole chunk, or the column of blocks over a place.
- `connected glass at there`: every glass block joined to that one; `structure at there`: everything attached.
- `all ice within 20`: only the blocks that are ice.
- `A and B`, `A except B`, `A inside B`: areas joined, cut and overlapped.

![scene: box of stone 7 by 1 by 7 => fill from there + 3 west + 1 up to there + 3 east + 1 up with gold]

```cmd
select from there to there + 6 east + 4 up + 6 south
select around me radius 10
pos1 there
pos2 there + 5 east + 3 up
expand selection 2 up
contract selection by 1
deselect
fill selection except from there to there + 2 up with glass
```

## Blocks: textures, shapes and mixes

What a command makes is a block, written in the order you would say it: what it is made of, its shape, then how it
is turned, sized or mixed. Every texture and shape in the creative menu has a name (the reference lists them all),
and everyday names work too: `cobblestone`, `oak`, `cube`, `ball`, `post`.

![blocks: oak planks; oak stairs; stone slab; glass pane; iron fence; lamp warm lantern; stone and moss veins 30%; sand and snow top 40%]

- **Texture and model:** `ice` is an ice cube; `ice slab` a slab; `slab` alone takes the texture you hold. When a kind
  of block is matched (`delete ice`), a texture alone means every shape of it, and `ice cube` or `icecube` only
  whole cubes.
- **Mixes:** `<texture> and <texture> <mix> [amount%] [parameter value]...`, for example
  `stone and moss veins 30% scale 2 seed 7`. The mixes are noise, veins, spots, stripes, checker, gradient, edge, top,
  dither, cracks, random, luma, tint, sideways gradient and grid (with friendly names: `marbled`, `speckled`,
  `snowy top`, `banded`).
- **Turning:** `facing north` (or `facing me`, `facing away`), `upside down`, `on its side`, `hanging`, or one of the 24
  turns as `rot 0` to `rot 23`.
- **Any angle, size and offset,** as the rotation pad does: `turned 30` (about up), `turned 45 around x`,
  `tilted 15`, `rolled 10`, `mirrored left-right`, `sized 2` (bigger blocks become pieces), `sized 50%`,
  `offset 0.25 up`.
- **Real size:** furniture made at the size of the real thing (`dining chair`, `dining table`, `single bed`) is placed
  at that size, in pieces; `sized 2` makes it twice that.
- **Cornices:** a line or a curve of a cornice or a moulding follows the way at any slope, without steps, its back
  against the wall beside it: `line from here to there with stone cornice`; `thickness 2` makes it twice as big.
- **Roofs:** `roof selection with slate` puts a gable over the selection, its eaves on top of the lowest blocks;
  `pitch 35` makes it steeper, `facing south` makes one slope falling south, `thickness 2` makes it thicker. 45 is
  built of wedges, 26.6 of half wedges, gentle ones of layers, any other pitch of turned layers.
- **Layers:** up to four things share one cell: `place lantern inside there`, `glass pane + oak frame`. A thing goes
  inside only where its solid part does not overlap another's (plants, panes of no thickness and glass, leaves or
  water fit anywhere).
- **Variety:** `50% stone, 30% andesite, 20% gravel` picks one per block; `checker of stone and gold`,
  `stripes of oak planks and birch planks`, `gradient from stone to snow upward`.
- **Colours:** any texture in any colour, before it (`red marble`, `#c03020 planks`) or after it (`marble coloured
  #c03020 multiply 60%`), and each texture of a mix its own (`stone and blue moss`). `paint selection with ochre`
  colours blocks and keeps their textures. The reference lists how a colour can lie on a texture and every colour's
  name.

![blocks: stone stairs turned 30; gold sized 50%; stone and gold checker; stone bricks and moss edge; oak stairs upside down; copper slab tilted 20]

![blocks: marble coloured #c03020; vermilion oak planks; stone and moss coloured olive veins 30%; glass coloured blue; stone bricks coloured ochre multiply; marble coloured ultramarine soft light; lamp white coloured orange; oak planks and oak planks coloured imperial yellow checker]

![scene: fill from there + 3 west + 1 up to there + 3 east + 3 up with 50% stone, 30% andesite, 20% gravel]

```cmd
place oak stairs facing north at there + 1 up
place stone and moss veins 30% slab upside down at there + 1 up
place glass sized 2 turned 30 at there + 1 up
place lantern inside there
fill selection with 70% stone, 30% andesite
paint selection with sandstone
paint selection with ochre multiply 60%
place marble coloured #c03020 and moss coloured olive veins at there + 1 up
reshape selection into slab
give stone and moss veins 30% slab to me
```

`paint` changes what blocks are made of and keeps their shapes; `reshape` changes their shapes and keeps what they
are made of; `unmix` takes a mix apart. `inspect` (or I on a PC) says what the block you look at is, and the exact
`place` line that makes it again.

## Shapes

Round shapes (balls, domes, cylinders, discs, cones, pyramids, prisms) and turned boxes are smooth: the blocks their
surface crosses are trimmed to it exactly, so even small ones are round. `stepped` keeps whole blocks, wherever a
block's middle is inside the shape.
Every shape takes `at` (without it, it stands on the block you look at), `of <block>` (without it, what you hold),
`hollow` or `thickness N` (only a shell), `open` (no ends), `keep` (only fills air), `replacing <what>`,
`pointing <direction>` (which way its top points), `turned` and `tilted`.

![scene: sphere of stone radius 5 hollow]

![scene: cylinder of oak planks radius 3 height 7]

![scene: dome of glass radius 5]

![scene: cone of red sandstone radius 4 height 9]

![scene: torus of gold radius 6 tube 1]

![scene: arch of stone bricks width 9 height 8 band 2]

![scene: helix of copper radius 4 height 12 turns 2]

![scene: staircase of oak planks height 6 width 3]

![scene: prism of sandstone radius 4 height 5 sides 6]

![scene: write "HI" with gold scale 1 depth 1]

```cmd
sphere of glass radius 8
ellipsoid of stone size 6 4 6
box of planks 9 by 5 by 9 hollow
cylinder of stone radius 3 height 12 pointing east
cone of snow radius 6 height 10
pyramid of sandstone radius 8
torus of gold radius 8 tube 2
disc of stone radius 6
arch of stone bricks width 9 height 8 turned 90
helix of copper radius 4 height 12 turns 3
ramp of stone height 4 width 3
staircase of oak planks height 8 width 2
prism of stone radius 5 height 6 sides 8
write "Welcome" with gold scale 2
line from there to there + 10 up + 10 east with iron thickness 1
curve through there, there + 8 up + 4 east, there + 16 east with copper
```

## Copy, move, rotate, resize

These work on what you name, or the selection when nothing is named, and the selection goes along with what moved.
While you type, the world shows where the result goes (a light cyan box, turned with it).

![scene: fill from there + 1 up to there + 2 east + 2 up with stone bricks; place gold at there + 3 up => clone from there + 1 up to there + 2 east + 3 up by 4 east times 2]

```cmd
copy selection
paste at there
paste at ~ ~ ~5 rotated 90 mirrored left-right
cut selection then paste at there + 10 up
move selection 5 up
move selection to there
clone selection 8 north 5 times
stack selection 3 up gap 1
```

**Quarter turns** about any axis stay on the grid and are exact: stairs face the new way and every block's own turn,
size, offset and mirror go with it, so four quarter turns give back exactly what was there. **Any other angle** turns
the build the way a grabbed thing turns: it becomes one body, drawn and lit turned, resting on what is under it.

![scene: fill from there + 1 up to there + 4 east + 1 up with stone bricks; place oak stairs facing east at there + 4 east + 2 up => rotate from there + 1 up to there + 4 east + 2 up by 90 around there + 1 up]

```cmd
rotate selection 90
rotate selection 45 around there
rotate selection 90 around x
rotate selection half turn
tilt selection 30
roll selection 90
```

**Mirrors** make mirror images (stairs face the other way); `mirror selection to the east` makes a mirrored copy beside
it, so you build one half and mirror the other:

![scene: fill from there + 1 up to there + 1 east + 4 up with stone bricks; place oak stairs facing west at there + 2 east + 1 up => mirror from there + 1 up to there + 2 east + 4 up to the east]

```cmd
mirror selection
mirror selection along x
mirror selection up-down
mirror selection to the east
```

**Resize** makes things bigger or smaller. A whole number makes every block that many times bigger, exactly (a slab
twice as big is two blocks wide and one tall); other sizes take the nearest block.

![scene: place stone at there + 1 up; place oak stairs facing south at there + 2 up => resize from there + 1 up to there + 2 up by 3 about there + 1 up]

```cmd
resize selection by 2
resize selection by 50%
resize selection to 20 10 20
resize selection by 1 2 1
```

## Land, plants and buildings

The land can be shaped like clay: `hill`, `crater`, `raise`, `lower`, `flatten`, `smooth` (steps become slopes),
`roughen`, `erode` and `dilate`. `cover` lays a layer on top, `scatter` sprinkles plants or stones, and `naturalize`
turns stone faces into grass and dirt.

![scene: hill at there radius 9 height 6]

![scene: crater at there radius 7 depth 4]

```cmd
hill at there radius 15 height 10
crater at there radius 8 depth 5
flatten selection
smooth selection
raise selection by 3
cover selection with snow
scatter flower red tuft on grass in selection chance 10%
naturalize selection
```

Trees, forests and buildings are made by the same code that makes the world, so they look like what you find
exploring and sit on the ground the same way:

![scene: tree oak at there seed 3]

![scene: build well at there seed 2]

```cmd
tree oak at there
tree pine at there snowy
tree palm at there seed 4
forest around me radius 40
forest selection birch density 80% spacing 12
build house at there
build nordic tower at there stories 5
build ruin at there facing south
```

Water, fire and explosions: `flood` fills a hollow with water to the brim (it will not pour into a hole without a
bottom), `drain` empties it, `ignite` and `extinguish` start and put out fires, `explode` and `nuke` blow things up
(they cannot be undone), `drop` makes blocks come loose and fall, `launch` throws them.

![scene: box of stone 7 by 3 by 7 hollow open => flood there + 1 up]

```cmd
flood there + 1 up
drain selection
ignite at there
extinguish
explode at there power 20
drop selection
launch selection toward north speed 20
```

## Variables and logic

A `$variable` keeps a value: a number, a place, an area, a block, a kind of block, players or text. `let` makes one
for you, `global` one every player and command block shares, and `set` or `+=` changes it:

![scene: let $h = 1; repeat 6 times { fill from there + $h east to there + $h east + $h up with stone bricks; $h += 1 }]

```cmd
let $h = 1; repeat 6 times { fill from there + $h east to there + $h east + $h up with stone bricks; $h += 1 }
let $spot = there
let $wall = from ~ ~ ~ to ~10 ~5 ~
global $score = 0
set $score to $score + 1
say "score: $score"
```

Loops and choices:

- `repeat N times { ... }`, `repeat while <condition> { ... }`, `repeat until <condition> { ... }`.
- `for each $p in everyone { ... }`, `for each $i from 1 to 10 step 2 { ... }`, `for each $c in tnt within 20 { ... }`.
- `if <condition> { ... } else { ... }` and `unless`.
- `wait 2 s`, `after 5 s { ... }`, `every 1 s for 10 s { ... }` (a task that goes on in the background; `tasks` lists
  them and `stop` stops them).

![scene: for each $i from 0 to 8 { place gold at there + $i east + ($i % 3) up }]

```cmd
for each $i from 0 to 8 { place gold at there + $i east + ($i % 3) up }
for each $p in everyone { place glass under $p }
if there is ice under me then say cold
if $x > 3 { say big } else { say small }
if count of tnt in selection >= 4 then say many
if me is within 5 of spawn and time is night then say home
repeat while $x < 10 { $x += 1 }
every 1 s for 10 s { place lamp warm at there + 1 up; wait 0.5 s; delete there + 1 up }
after 5 s { say "five seconds" }
tasks
stop all tasks
```

Conditions compare numbers (`$x > 3`, `count of tnt in selection >= 4`, `there.y < 10`), test blocks
(`there is ice under me`, `there is stone`), test players (`@bob is flying`, `me is within 5 of spawn`) and the time
(`time is night`), joined with `and`, `or` and `not`.

Nothing a command does can freeze the game: commands get a slice of each frame, loops go on in the next frame when
they run long, and one run stops with an error after a million statements.

## Your own commands and mods

`define` teaches the world a command. Its `$values` are what comes after its name when you use it, and it is suggested
and coloured like a built-in one, for every player in a shared game:

![scene: define lamppost $h { fill from there + 1 up to there + $h up with stone bricks; place lantern at there + $h up + 1 up } => lamppost 6]

```cmd
define lamppost $h { fill from there + 1 up to there + $h up with stone bricks; place lantern at there + $h up + 1 up }
lamppost 6
define tower $h { cylinder of stone radius 3 height $h at there; dome of glass radius 3 at there + $h up }
tower 20
alias ss = sphere of stone
alias day = time noon
definitions
undefine tower
```

Definitions, aliases, global variables and rules are saved with the world (in `commands.json`).

Mods (Lua) can add commands of their own, which then work exactly like the built-in ones (suggestions, colours,
`/help`, and a page of their own at the end of this list). A phrase's kind is one of number, place, area, blocks,
filter, block, players, time, angle, axis, direction, text, bool, commands, condition, word, name, size or any:

```
game.command{
  name = "greet", synonyms = {"hello"}, help = "says hello to players",
  object = "players", object_required = true,
  phrases = { {keys = "with", kind = "text", help = "what to say"} },
  flags = {"loud"},
  examples = {"greet me with \"hi\""},
  run = function(ctx, args)          -- ctx: player, pos, there, self, line; args: object, phrases, flags
    for _, name in ipairs(args.object) do game.chat(name .. ": " .. (args.with or "hello")) end
    return "greeted " .. #args.object  -- what the command says (false, "why" for an error)
  end,
}
game.on("command", function(who, line) return not line:find("nuke") end)  -- false: the line does not run
game.command_block(8, 13, -8, {text = "say tick", trigger = "every", param = 2})  -- reads or changes one
```

`game.run(line)` runs a line of commands as the player and gives back a job: `job.ok` says whether the line could be
read (if not, `job.error` says why and `job.column` where), and once it has finished `job.done` is true and
`job.blocks` says how many blocks it changed (`job.ok` false and `job.error` if it failed on the way). Big edits take
a few frames, so `game.run` returns before they are done; to go on afterwards, pass a function, called with the job.
Lines given the same `undo` name come off with one `/undo` (each line on its own otherwise; a line of several
commands always undoes as one):

```
game.on("world_ready", function()   -- the ground around the player is there (world_loaded comes earlier)
  local job = game.run("fill from 0 40 0 to 4 44 4 with glass", {undo = "tower", on_done = function(job)
    if not job.ok then game.chat("tower: " .. job.error) return end
    game.run("place lamp at 2 45 2", {undo = "tower"})
  end})
  if not job.ok then game.log("line " .. job.column .. ": " .. job.error) end
end)
game.after(2, function() game.chat("two seconds later") end)   -- once, after that many seconds
game.on("tick", function(dt) end)                               -- every frame
local s = game.get(2, 45, 2)          -- the block there (0: air)
local layers = game.layers(s)         -- what it is: {{model = "full", tex = "lamp_warm", ...}} (and static = true)
-- a turned, sized or moved piece also has xf (this game's number for it) and transform = {q = {x, y, z, w} (the turn,
-- times 32767), mirror, size (1/16 voxel), off = {x, y, z} (1/16 voxel), piece = {x, y, z} (its cell of the block)}
game.set(2, 46, 2, game.state{model = "full", tex = "stone", static = true})  -- static: stays put
```

`game.shape{...}` and `game.carve{...}` make a shape, or carve one out, from a table the way the shape and `carve`
commands do (smooth unless `stepped = true`), and give back a job as `game.run` does (`undo`, `quiet` and `on_done`
too):

```
game.shape{"sphere", block = "stone", radius = 6, at = {0, 50, 0}, hollow = true, undo = "cave"}
game.carve{"tunnel", radius = 2, height = 20, at = {0, 50, 0}, pointing = "north", undo = "cave"}
game.carve{with = "slab stone", at = {4, 45, 2}, tilted = 30, sized = 2}   -- a block's own shape, turned and sized
```

`game.stamp{...}` lands what a box holds somewhere else, the way the `stamp` command does: turned any way, sized,
in copies, stepped or carved out of what is there, without touching anyone's clipboard:

```
game.stamp{from = {0, 40, 0}, to = {4, 48, 4}, at = {20, 40, 0}, turned = 30}
game.stamp{from = {0, 40, 0}, to = {4, 40, 0}, at = {2, 41, 0}, turned = 30, copies = -12}   -- a spiral stair
game.stamp{area = "selection", at = {10, 45, 3}, sized = 2, carved = true}   -- its shape cut out, twice the size
```

## Command blocks

Any block with the `command` texture is a command block, whatever its shape and even mixed with another texture. It
keeps commands and runs them when its trigger says:

![blocks: command; command stairs; command slab; stone and command checker]

- **Open one:** in Tweak mode (the mode list on a phone), tap it; on a PC hold the right button on it. Its panel has
  the commands (coloured, with suggestions, as many lines as you like), when it runs, on and off, Run, and what it said.
- **Triggers:** `manually` (only when something runs it), `every 2 s`, `when a player is near 5`,
  `while a player is near 5 every 1 s`, `when stepped on`, `when touched`, `on load`, `when a neighbour changes`,
  `on signal door`.
- Inside a block, `self` (and `here`) is the block itself, `me` and `player` are the player who set it off (or the
  nearest one), and `there` is where that player looks.

Commands make command blocks too, with their commands and trigger:

![scene: place command block at there + 1 up running { say tick } every 2 s; place lamp warm at there + 2 up]

```cmd
place command block at there + 1 up running { say tick } every 2 s
place command block at there running { fill from 0 40 0 to 0 42 0 with air } on signal door
set commands of there to { place lamp warm above self; wait 1 s; delete above self }
set trigger of there to when stepped on
run block at there
signal door
disable command blocks in selection
output of there
```

Blocks run other blocks (`run block at`), or every block listening to a signal (`signal door`), so they chain without
end:

![diagram: chain]

A block runs at most once a tick, so a block that runs itself is a clock, not a freeze; a chain deeper than 64 blocks in
one tick goes on in the next tick. Copying, moving, rotating, cutting and pasting take the blocks' commands along, as
does picking one up with Grab; undo brings them back. `rule command blocks off` stops every block in the world.

## Named places, behaviours and pictures

The world can keep names for its places. A **zone** is an area of any shape (zones can lie inside zones); a **mark** is
one spot. Nothing shows them in the world: commands use them as they use any area or place.

![scene: cylinder of stone bricks radius 3 height 8; zone tower is cylinder at there radius 3 height 8 => fill zone tower with glass]

```cmd
zone tower is cylinder at there radius 3 height 8 about the watch tower
mark gate at there about the main gate
fill zone tower with glass
tp me to mark gate
zones
marks
```

The world can also run commands by itself whenever something happens, with no command block: these are behaviours.
In them `$player` is who set it off, `$block` the block it happened at and `$blocks` the blocks it found.

```cmd
whenever i walk on water { place ice at $block }
whenever someone enters zone tower { say welcome $player }
whenever every 10 s { time add 1 hour } named clock
behaviours
unhook clock
```

A few commands look at a place exactly, without changing it: `scan` counts each kind of block and where it lies,
`shape of` gives its exact shape (down to parts of a block), and `slice` and `map` draw one layer, or the view from
above, as letters.

```cmd
scan zone tower
shape of zone tower
slice zone tower
map around me radius 20
```

`picture` takes a picture in which every pixel knows the block it shows and how far away it is. `highlight` colours
the pixels that show something, `read picture` turns a picture into letters and `pixel` tells about one pixel.
Pictures are saved with the world.

```cmd
picture of zone tower named tower
highlight glass in picture tower as red
read picture tower
pixel 80 45 of picture tower
```

## Colours and keys

Every word is coloured by what it is, the same everywhere commands appear (the chat, command blocks, these lessons).
The letters say what a word is; their outline adds a second meaning, and lines under and over words point at areas,
mistakes and guesses:

![diagram: colours]

- Commands are gold, outlined green when they make blocks, red when they remove or replace, blue when they only look.
- Textures are in their own colour (outlined green for what is made, amber for what is matched); shapes are cyan.
- Numbers are light green; in coordinates their outlines are red, green and blue for x, y and z.
- Places are violet; players pink (outlined white for the person, orange for where they stand).
- Variables and your own commands are lavender; logic (if, repeat, every, wait) is orange; keywords grey; braces take
  a colour for each depth; text is tan; comments are dim.
- An area has a line over it in its colour, the same colour its outline has in the world.
- A red wavy line is a mistake; a yellow dotted line is something assumed (no shape named: a cube).

On a PC:

![diagram: keys]

On a phone (held sideways):

![diagram: phone]

Suggestions come from what fits where you type: commands, keywords, textures and shapes (with their pictures),
places, players, variables and your own commands. Typos still find what you meant (`stne` finds `stone`).

## Undo, limits and playing together

Every command that changes blocks can be undone, one command at a time, with the blocks exactly as they were
(command blocks' commands too). `history` lists what can be undone.

![scene: sphere of stone radius 4 => undo]

```cmd
undo
undo 3
redo
history
cancel
```

- There is no limit on how many blocks one command changes or on how long a line is (a command that only has to
  find blocks, such as `delete connected stone`, looks through at most 64,000,000).
- Big commands are built in slices, a little every frame, so the game never stalls; the toast shows how far along
  they are and `cancel` stops them. Places that are not loaded load while they are built.
- In a shared game the host runs every command. Visitors' commands go to the host, which runs them and sends the
  blocks back to everyone; the host can turn "Visitors can use commands" off on the Multiplayer screen. Command
  blocks run on the host only, and every player sees what they build.
- What a world was taught (definitions, aliases, global variables, rules, command blocks) is saved with it.

## Building by hand

Everything commands build, you can also build by hand in Place and Break, on a phone as on a PC. What you hold shows
first as a see-through ghost, the rotation pad turns, mirrors and sizes whatever it is, and each action is one step
of `undo`, the same list commands use.

- **The Build wheel** (hold Left Alt on a PC; hold the mode button on a phone, or tap the shape chip left of the pad)
  picks a shape: Single (a tap), Line, Wall, Floor, Box, Ball, Prism, Circle or Face, filled, hollow or a frame.
- **Points:** a PC sets a shape's points with the right button (in Break the left), the last one builds. On a phone,
  hold a block a moment and drag, or tap the start and then the end; handles move the points and the tick builds.
  Extra points (X on a PC, + Point on a phone) bend a line into a curve, curve a wall, give a floor its corners.
- **Smooth or Stepped:** smooth shapes trim their edge blocks to the exact surface and lay slanted lines and walls
  from turned blocks, as the shape commands do; stepped keeps whole blocks.

![scene: sphere of stone radius 4]

![scene: sphere of stone radius 4 stepped]

- **Face** pushes the flat face you aim at out a layer at a time (Place), or pulls it in (Break). Commands do
  the same: `extrude face at there by 3`, `pull face at there by 1`.
- **Carve** (the wheel, for Break): the held block, turned and sized by the pad, is the tool, and its exact shape is
  cut out of what you aim at. A copied build carves too, as `carve` does with a shape:

![scene: box of stone 7 by 4 by 7 => carve sphere radius 3 at there + 4 up]

- **Repeats** do each action again: Mirror, Array, Radial (4 at most, chained), and Random takes the blocks from
  the hotbar slots you tick.
- **Select** (B on a PC, or the mode list): two corners make a box. Copy, cut, paste, duplicate, move, stack, smear,
  erase, fill, replace, mirror or extrude it. A pasted copy floats as a ghost the pad turns and sizes, and lands
  exactly (every block keeps its turn, size and offset), stepped, loose, or carved out of what is there. `paste`
  does the same: `paste turned 30`, `paste sized 2`, `paste turned 15 copies 6` (a twisting row from where it was
  copied to here) and `paste carved`.
- **Powers:** Air (place in the air), Replace (swap the block you aim at), Fast (keep placing or breaking where the
  aim sweeps), Static, Far reach and No clip.

On a PC:

![diagram: buildkeys]

**Survival building** keeps every tool and power but limits what one action reaches: 15 voxels from you, 32 a side,
1,024 blocks and 8 copies at once, and a selection of 32 a side; Far reach and No clip are off. A ghost past a limit
fades, crossed, and says why. In a shared game it is the host's setting, and the host checks everyone's building.

```cmd
building survival
building creative
rule survival building off
carve sphere radius 3
sphere of stone radius 6 stepped
```

<!-- REFERENCE BEGINS: made by the game (trivox_tests --docs data/docs/commands.md); do not edit by hand -->

# Reference

Every command, grouped as `/help` lists them. A word in <angle brackets> is a value to write there; what is in [square brackets] may be left out; phrases may come in any order. The examples run as they are (in a world where you look at a block).

## Commands: Build

### place

places a block (or a bigger turned block) at a place; the block you look at if none is given (makes blocks). Also: `put`, `set`, `add` or `setblock`.

    place <block> [at <place>] [inside <place (in what is there)>] [force|static]

- the words right after it: a block (block), needed
- `at`: a place, place (the keyword may be left out)
- `inside` or `into`: a place, place (in what is there)
- flag `force`
- flag `static`, `anchored` or `pinned`

```cmd
place ice under me
place oak stairs facing north at 10 40 -3
place lantern inside there
place stone and moss veins 30% slab upside down at there + 1 up
place glass sized 2 turned 30 at ~ ~2 ~
place marble coloured #c03020 at there + 1 up
place vermilion oak stairs facing north at there + 1 up
```

### fill

fills an area with a block (cube when no model is given) (makes blocks).

    fill <area> with <block> [replacing <what blocks>] [hollow|outline|frame|walls|floor|ceiling|keep|force|static]

- the words right after it: an area (area), needed
- `with` or `using`: a block, block (needed)
- `replacing`, `only` or `where`: what blocks
- flag `hollow`
- flag `outline` or `shell`
- flag `frame` or `edges`
- flag `walls`
- flag `floor`
- flag `ceiling` or `roof`
- flag `keep`, `keeping`, `only air` or `only empty`
- flag `force`
- flag `static`, `anchored` or `pinned`

```cmd
fill from 0 40 0 to 10 45 10 with stone
fill selection with oak planks hollow
fill around me radius 6 with glass replacing air
fill selection with 70% stone, 30% andesite
fill from ~-5 ~ ~-5 to ~5 ~4 ~5 with stone bricks walls
```

hollow: the inside becomes air; outline: only the outer layer; frame: only the edges; walls, floor, ceiling: those sides; keep: only where there is air

### replace

replaces blocks of a kind with another block (in the selection, or within 16 of you) (removes or replaces blocks). Also: `swap` or `change`.

    replace <what blocks> with <block> [in <area>] [force|static]

- the words right after it: what blocks, needed
- `with`, `by`, `for` or `into`: a block, block (needed)
- `in` or `inside`: an area, area (the keyword may be left out)
- flag `force`
- flag `static`, `anchored` or `pinned`

```cmd
replace ice with water
replace stone with stone bricks in selection
replace grass or dirt with sand within 20
```

### delete

removes blocks: a kind of block (in the selection, or within 16 of you), or everything in an area (removes or replaces blocks). Also: `remove`, `clear`, `erase`, `break`, `destroy` or `del`.

    delete <what blocks or area> [in <area>] [force]

- the words right after it: what (blocks or an area) (what blocks or area), needed
- `in` or `inside`: an area, area (the keyword may be left out)
- flag `force`

```cmd
delete ice
delete there
delete selection
delete all glass within 30
delete lanterns in selection
```

a kind of block takes only its layers: delete lantern leaves the glass a lantern was inside

### paint

gives blocks another texture (or only a colour: they keep their textures) and keeps their shapes (makes blocks). Also: `retexture`, `color`, `colour`, `recolor` or `recolour`.

    paint <what blocks or area> with <texture> [in <area>] [force|static]

- the words right after it: what (blocks or an area) (what blocks or area), needed
- `with`, `using`, `to` or `as`: a block, texture (needed)
- `in` or `inside`: an area, area (the keyword may be left out)
- flag `force`
- flag `static`, `anchored` or `pinned`

```cmd
paint stairs with oak
paint selection with stone and moss veins 30%
paint there with gold
paint selection with ochre multiply 60%
paint red marble with no colour
```

### make static

makes blocks stay where they are: sand does not fall, water does not flow, a build does not drop (makes blocks). Also: `static`, `anchor`, `pin` or `freeze in place`.

    make static <what blocks or area> [in <area>] [force]

- the words right after it: what (blocks or an area) (what blocks or area), needed
- `in` or `inside`: an area, area (the keyword may be left out)
- flag `force`

```cmd
make static selection
make static gravel in selection
anchor there
```

Blocks placed with the word static are static from the start (fill selection with gravel static), and so are those placed while Static is on in the placing settings (R, or hold the middle of the rotation pad). A static block is still broken, painted and blown up as any other; fire does not catch on it, and what is built on it is held up as if it stood on the ground. count static in selection finds them, and make loose lets them move again.

### make loose

lets static blocks move again: sand falls, water flows, what nothing holds up drops (makes blocks). Also: `unstatic`, `unanchor` or `unpin`.

    make loose <what blocks or area> [in <area>] [force]

- the words right after it: what (blocks or an area) (what blocks or area), needed
- `in` or `inside`: an area, area (the keyword may be left out)
- flag `force`

```cmd
make loose selection
make loose static within 10
```

### reshape

gives blocks another shape and keeps what they are made of (removes or replaces blocks). Also: `remodel`, `shape` or `make into`.

    reshape <what blocks or area> into <shape> [in <area>] [force|static]

- the words right after it: what (blocks or an area) (what blocks or area), needed
- `into`, `to`, `as` or `like`: a block, shape (needed)
- `in`: an area, area
- flag `force`
- flag `static`, `anchored` or `pinned`

```cmd
reshape selection into slab
reshape stone within 5 into stairs facing north
reshape glass in selection into pane
```

### unmix

mixed blocks become their main texture alone (removes or replaces blocks). Also: `unblend` or `plain`.

    unmix <what blocks or area> [in <area>] [force]

- the words right after it: what (blocks or an area) (what blocks or area), needed
- `in`: an area, area
- flag `force`

```cmd
unmix selection
unmix stone within 10
```

## Commands: Shapes

### sphere

a ball of blocks (radius 5: 11 blocks across) (makes blocks). Also: `ball` or `orb`.

    sphere [<what it is made of (what you hold when not given)>] [radius <radius (blocks)>] [diameter <diameter>] [size <diameter>] [of <block>] [at <place>] [pointing <which way its top points>] [turned <angle about its axis>] [tilted <angle its top leans away>] [thickness <hollow: how thick its wall is>] [replacing <what it may replace>] [hollow|open|keep|force|stepped|static]

- the words right after it: a block (what it is made of (what you hold when not given)), may be left out
- `radius` or `r`: a number, radius (blocks) (the keyword may be left out)
- `diameter`, `across` or `wide`: a number, diameter
- `size` or `sized`: a size, diameter
- `of`, `with`, `using`, `made of` or `out of`: a block, block
- `at`, `on`, `centered on`, `centred on` or `around`: a place, place (the keyword may be left out)
- `pointing`, `along`, `lying` or `axis`: an axis, which way its top points
- `turned` or `rotated`: an angle, angle about its axis
- `tilted` or `tipped`: an angle, angle its top leans away
- `thickness`, `thick`, `wall`, `walls` or `shell`: a number, hollow: how thick its wall is
- `replacing` or `only replacing`: what blocks, what it may replace
- flag `hollow` or `empty`
- flag `open`, `no ends` or `open ends`
- flag `keep`, `keep blocks` or `only air`
- flag `force`
- flag `stepped`, `blocky` or `whole blocks`
- flag `static`, `anchored` or `pinned`

```cmd
sphere of glass radius 5
sphere of stone 8 at there
ball of ice radius 4 hollow
sphere of water radius 10 hollow thickness 2
sphere of stone radius 6 stepped
```

balls, domes, cylinders, discs, cones, pyramids, prisms and turned boxes are smooth: the blocks their surface crosses are trimmed to it exactly, so a ball is round (stepped: whole blocks only, where a block's centre is inside; a shape too big to round is stepped). The others are whole blocks. Without `at` it stands on the face you look at. hollow keeps a wall one block thick (thickness N: N blocks); open leaves its ends off. keep only fills air, replacing only changes what matches

### ellipsoid

a stretched ball: its three radii (makes blocks). Also: `egg` or `oval`.

    ellipsoid [<what it is made of (what you hold when not given)>] [size <radii (6 4 6)>] [radius <radius (blocks)>] [of <block>] [at <place>] [pointing <which way its top points>] [turned <angle about its axis>] [tilted <angle its top leans away>] [thickness <hollow: how thick its wall is>] [replacing <what it may replace>] [hollow|open|keep|force|stepped|static]

- the words right after it: a block (what it is made of (what you hold when not given)), may be left out
- `size` or `sized`: a size, radii (6 4 6) (the keyword may be left out)
- `radius` or `r`: a number, radius (blocks) (the keyword may be left out)
- `of`, `with`, `using`, `made of` or `out of`: a block, block
- `at`, `on`, `centered on`, `centred on` or `around`: a place, place (the keyword may be left out)
- `pointing`, `along`, `lying` or `axis`: an axis, which way its top points
- `turned` or `rotated`: an angle, angle about its axis
- `tilted` or `tipped`: an angle, angle its top leans away
- `thickness`, `thick`, `wall`, `walls` or `shell`: a number, hollow: how thick its wall is
- `replacing` or `only replacing`: what blocks, what it may replace
- flag `hollow` or `empty`
- flag `open`, `no ends` or `open ends`
- flag `keep`, `keep blocks` or `only air`
- flag `force`
- flag `stepped`, `blocky` or `whole blocks`
- flag `static`, `anchored` or `pinned`

```cmd
ellipsoid of stone size 8 4 8
ellipsoid of leaves size 5 7 5 at there
```

balls, domes, cylinders, discs, cones, pyramids, prisms and turned boxes are smooth: the blocks their surface crosses are trimmed to it exactly, so a ball is round (stepped: whole blocks only, where a block's centre is inside; a shape too big to round is stepped). The others are whole blocks. Without `at` it stands on the face you look at. hollow keeps a wall one block thick (thickness N: N blocks); open leaves its ends off. keep only fills air, replacing only changes what matches

### dome

half a ball standing on its flat side (makes blocks). Also: `hemisphere` or `half sphere`.

    dome [<what it is made of (what you hold when not given)>] [radius <radius (blocks)>] [diameter <diameter>] [size <diameter>] [of <block>] [at <place>] [pointing <which way its top points>] [turned <angle about its axis>] [tilted <angle its top leans away>] [thickness <hollow: how thick its wall is>] [replacing <what it may replace>] [hollow|open|keep|force|stepped|static]

- the words right after it: a block (what it is made of (what you hold when not given)), may be left out
- `radius` or `r`: a number, radius (blocks) (the keyword may be left out)
- `diameter`, `across` or `wide`: a number, diameter
- `size` or `sized`: a size, diameter
- `of`, `with`, `using`, `made of` or `out of`: a block, block
- `at`, `on`, `centered on`, `centred on` or `around`: a place, place (the keyword may be left out)
- `pointing`, `along`, `lying` or `axis`: an axis, which way its top points
- `turned` or `rotated`: an angle, angle about its axis
- `tilted` or `tipped`: an angle, angle its top leans away
- `thickness`, `thick`, `wall`, `walls` or `shell`: a number, hollow: how thick its wall is
- `replacing` or `only replacing`: what blocks, what it may replace
- flag `hollow` or `empty`
- flag `open`, `no ends` or `open ends`
- flag `keep`, `keep blocks` or `only air`
- flag `force`
- flag `stepped`, `blocky` or `whole blocks`
- flag `static`, `anchored` or `pinned`

```cmd
dome of glass radius 8
dome of stone bricks radius 12 hollow
dome of glass radius 6 pointing down
```

balls, domes, cylinders, discs, cones, pyramids, prisms and turned boxes are smooth: the blocks their surface crosses are trimmed to it exactly, so a ball is round (stepped: whole blocks only, where a block's centre is inside; a shape too big to round is stepped). The others are whole blocks. Without `at` it stands on the face you look at. hollow keeps a wall one block thick (thickness N: N blocks); open leaves its ends off. keep only fills air, replacing only changes what matches

### cylinder

a round column (tube and pipe: hollow and open) (makes blocks). Also: `tube`, `pipe`, `column`, `pillar` or `cyl`.

    cylinder [<what it is made of (what you hold when not given)>] [radius <radius (blocks)>] [height <height>] [diameter <diameter>] [size <diameter and height>] [of <block>] [at <place>] [pointing <which way its top points>] [turned <angle about its axis>] [tilted <angle its top leans away>] [thickness <hollow: how thick its wall is>] [replacing <what it may replace>] [hollow|open|keep|force|stepped|static]

- the words right after it: a block (what it is made of (what you hold when not given)), may be left out
- `radius` or `r`: a number, radius (blocks) (the keyword may be left out)
- `height`, `high` or `tall`: a number, height
- `diameter`, `across` or `wide`: a number, diameter
- `size` or `sized`: a size, diameter and height
- `of`, `with`, `using`, `made of` or `out of`: a block, block
- `at`, `on`, `centered on`, `centred on` or `around`: a place, place (the keyword may be left out)
- `pointing`, `along`, `lying` or `axis`: an axis, which way its top points
- `turned` or `rotated`: an angle, angle about its axis
- `tilted` or `tipped`: an angle, angle its top leans away
- `thickness`, `thick`, `wall`, `walls` or `shell`: a number, hollow: how thick its wall is
- `replacing` or `only replacing`: what blocks, what it may replace
- flag `hollow` or `empty`
- flag `open`, `no ends` or `open ends`
- flag `keep`, `keep blocks` or `only air`
- flag `force`
- flag `stepped`, `blocky` or `whole blocks`
- flag `static`, `anchored` or `pinned`

```cmd
cylinder of stone radius 3 height 10
tube of glass radius 4 height 20
pipe of iron radius 2 height 30 pointing east
pillar of marble radius 1 height 12
```

balls, domes, cylinders, discs, cones, pyramids, prisms and turned boxes are smooth: the blocks their surface crosses are trimmed to it exactly, so a ball is round (stepped: whole blocks only, where a block's centre is inside; a shape too big to round is stepped). The others are whole blocks. Without `at` it stands on the face you look at. hollow keeps a wall one block thick (thickness N: N blocks); open leaves its ends off. keep only fills air, replacing only changes what matches

### cone

a round cone, its point at the top (makes blocks). Also: `spike`.

    cone [<what it is made of (what you hold when not given)>] [radius <radius (blocks)>] [height <height>] [diameter <diameter>] [size <diameter and height>] [of <block>] [at <place>] [pointing <which way its top points>] [turned <angle about its axis>] [tilted <angle its top leans away>] [thickness <hollow: how thick its wall is>] [replacing <what it may replace>] [hollow|open|keep|force|stepped|static]

- the words right after it: a block (what it is made of (what you hold when not given)), may be left out
- `radius` or `r`: a number, radius (blocks) (the keyword may be left out)
- `height`, `high` or `tall`: a number, height
- `diameter`, `across` or `wide`: a number, diameter
- `size` or `sized`: a size, diameter and height
- `of`, `with`, `using`, `made of` or `out of`: a block, block
- `at`, `on`, `centered on`, `centred on` or `around`: a place, place (the keyword may be left out)
- `pointing`, `along`, `lying` or `axis`: an axis, which way its top points
- `turned` or `rotated`: an angle, angle about its axis
- `tilted` or `tipped`: an angle, angle its top leans away
- `thickness`, `thick`, `wall`, `walls` or `shell`: a number, hollow: how thick its wall is
- `replacing` or `only replacing`: what blocks, what it may replace
- flag `hollow` or `empty`
- flag `open`, `no ends` or `open ends`
- flag `keep`, `keep blocks` or `only air`
- flag `force`
- flag `stepped`, `blocky` or `whole blocks`
- flag `static`, `anchored` or `pinned`

```cmd
cone of sand radius 5
cone of stone radius 4 height 20
cone of ice radius 2 height 8 pointing down
```

balls, domes, cylinders, discs, cones, pyramids, prisms and turned boxes are smooth: the blocks their surface crosses are trimmed to it exactly, so a ball is round (stepped: whole blocks only, where a block's centre is inside; a shape too big to round is stepped). The others are whole blocks. Without `at` it stands on the face you look at. hollow keeps a wall one block thick (thickness N: N blocks); open leaves its ends off. keep only fills air, replacing only changes what matches

### pyramid

a square pyramid (steps of one block when no height is given) (makes blocks). Also: `ziggurat`.

    pyramid [<what it is made of (what you hold when not given)>] [radius <radius (blocks)>] [height <height>] [size <base and height>] [of <block>] [at <place>] [pointing <which way its top points>] [turned <angle about its axis>] [tilted <angle its top leans away>] [thickness <hollow: how thick its wall is>] [replacing <what it may replace>] [hollow|open|keep|force|stepped|static]

- the words right after it: a block (what it is made of (what you hold when not given)), may be left out
- `radius` or `r`: a number, radius (blocks) (the keyword may be left out)
- `height`, `high` or `tall`: a number, height
- `size` or `sized`: a size, base and height
- `of`, `with`, `using`, `made of` or `out of`: a block, block
- `at`, `on`, `centered on`, `centred on` or `around`: a place, place (the keyword may be left out)
- `pointing`, `along`, `lying` or `axis`: an axis, which way its top points
- `turned` or `rotated`: an angle, angle about its axis
- `tilted` or `tipped`: an angle, angle its top leans away
- `thickness`, `thick`, `wall`, `walls` or `shell`: a number, hollow: how thick its wall is
- `replacing` or `only replacing`: what blocks, what it may replace
- flag `hollow` or `empty`
- flag `open`, `no ends` or `open ends`
- flag `keep`, `keep blocks` or `only air`
- flag `force`
- flag `stepped`, `blocky` or `whole blocks`
- flag `static`, `anchored` or `pinned`

```cmd
pyramid of sandstone radius 10
pyramid of stone size 21 by 15
pyramid of gold radius 4 hollow
```

balls, domes, cylinders, discs, cones, pyramids, prisms and turned boxes are smooth: the blocks their surface crosses are trimmed to it exactly, so a ball is round (stepped: whole blocks only, where a block's centre is inside; a shape too big to round is stepped). The others are whole blocks. Without `at` it stands on the face you look at. hollow keeps a wall one block thick (thickness N: N blocks); open leaves its ends off. keep only fills air, replacing only changes what matches

### box

a box of blocks, width by height by depth (makes blocks). Also: `cuboid`, `block box`, `rectangle` or `room`.

    box [<what it is made of (what you hold when not given)>] [size <width height depth>] [height <height>] [width <width>] [depth <depth>] [of <block>] [at <place>] [pointing <which way its top points>] [turned <angle about its axis>] [tilted <angle its top leans away>] [thickness <hollow: how thick its wall is>] [replacing <what it may replace>] [hollow|open|keep|force|stepped|static]

- the words right after it: a block (what it is made of (what you hold when not given)), may be left out
- `size` or `sized`: a size, width height depth (the keyword may be left out)
- `height`, `high` or `tall`: a number, height
- `width` or `wide`: a number, width
- `depth` or `deep`: a number, depth
- `of`, `with`, `using`, `made of` or `out of`: a block, block
- `at`, `on`, `centered on`, `centred on` or `around`: a place, place (the keyword may be left out)
- `pointing`, `along`, `lying` or `axis`: an axis, which way its top points
- `turned` or `rotated`: an angle, angle about its axis
- `tilted` or `tipped`: an angle, angle its top leans away
- `thickness`, `thick`, `wall`, `walls` or `shell`: a number, hollow: how thick its wall is
- `replacing` or `only replacing`: what blocks, what it may replace
- flag `hollow` or `empty`
- flag `open`, `no ends` or `open ends`
- flag `keep`, `keep blocks` or `only air`
- flag `force`
- flag `stepped`, `blocky` or `whole blocks`
- flag `static`, `anchored` or `pinned`

```cmd
box of stone 5 by 3 by 7
box of planks 9 by 5 by 9 hollow
room of stone bricks 12x6x10 hollow
box of glass 3 turned 45
```

balls, domes, cylinders, discs, cones, pyramids, prisms and turned boxes are smooth: the blocks their surface crosses are trimmed to it exactly, so a ball is round (stepped: whole blocks only, where a block's centre is inside; a shape too big to round is stepped). The others are whole blocks. Without `at` it stands on the face you look at. hollow keeps a wall one block thick (thickness N: N blocks); open leaves its ends off. keep only fills air, replacing only changes what matches

### torus

a ring: its radius, and how thick the ring is (makes blocks). Also: `ring`, `donut` or `doughnut`.

    torus [<what it is made of (what you hold when not given)>] [radius <radius (blocks)>] [tube <the ring's own radius>] [of <block>] [at <place>] [pointing <which way its top points>] [turned <angle about its axis>] [tilted <angle its top leans away>] [thickness <hollow: how thick its wall is>] [replacing <what it may replace>] [hollow|open|keep|force|stepped|static]

- the words right after it: a block (what it is made of (what you hold when not given)), may be left out
- `radius` or `r`: a number, radius (blocks) (the keyword may be left out)
- `tube`, `ring thickness` or `minor radius`: a number, the ring's own radius
- `of`, `with`, `using`, `made of` or `out of`: a block, block
- `at`, `on`, `centered on`, `centred on` or `around`: a place, place (the keyword may be left out)
- `pointing`, `along`, `lying` or `axis`: an axis, which way its top points
- `turned` or `rotated`: an angle, angle about its axis
- `tilted` or `tipped`: an angle, angle its top leans away
- `thickness`, `thick`, `wall`, `walls` or `shell`: a number, hollow: how thick its wall is
- `replacing` or `only replacing`: what blocks, what it may replace
- flag `hollow` or `empty`
- flag `open`, `no ends` or `open ends`
- flag `keep`, `keep blocks` or `only air`
- flag `force`
- flag `stepped`, `blocky` or `whole blocks`
- flag `static`, `anchored` or `pinned`

```cmd
torus of stone radius 10 tube 2
ring of gold radius 6 pointing north
donut of ice radius 8 tube 3 hollow
```

balls, domes, cylinders, discs, cones, pyramids, prisms and turned boxes are smooth: the blocks their surface crosses are trimmed to it exactly, so a ball is round (stepped: whole blocks only, where a block's centre is inside; a shape too big to round is stepped). The others are whole blocks. Without `at` it stands on the face you look at. hollow keeps a wall one block thick (thickness N: N blocks); open leaves its ends off. keep only fills air, replacing only changes what matches

### disc

a flat round floor, one block thick (or as high as you say) (makes blocks). Also: `disk`, `circle` or `round floor`.

    disc [<what it is made of (what you hold when not given)>] [radius <radius (blocks)>] [height <height>] [diameter <diameter>] [of <block>] [at <place>] [pointing <which way its top points>] [turned <angle about its axis>] [tilted <angle its top leans away>] [thickness <hollow: how thick its wall is>] [replacing <what it may replace>] [hollow|open|keep|force|stepped|static]

- the words right after it: a block (what it is made of (what you hold when not given)), may be left out
- `radius` or `r`: a number, radius (blocks) (the keyword may be left out)
- `height`, `high` or `tall`: a number, height
- `diameter`, `across` or `wide`: a number, diameter
- `of`, `with`, `using`, `made of` or `out of`: a block, block
- `at`, `on`, `centered on`, `centred on` or `around`: a place, place (the keyword may be left out)
- `pointing`, `along`, `lying` or `axis`: an axis, which way its top points
- `turned` or `rotated`: an angle, angle about its axis
- `tilted` or `tipped`: an angle, angle its top leans away
- `thickness`, `thick`, `wall`, `walls` or `shell`: a number, hollow: how thick its wall is
- `replacing` or `only replacing`: what blocks, what it may replace
- flag `hollow` or `empty`
- flag `open`, `no ends` or `open ends`
- flag `keep`, `keep blocks` or `only air`
- flag `force`
- flag `stepped`, `blocky` or `whole blocks`
- flag `static`, `anchored` or `pinned`

```cmd
disc of stone radius 8
circle of grass radius 12
circle of stone radius 10 hollow
disc of glass radius 5 pointing north
```

balls, domes, cylinders, discs, cones, pyramids, prisms and turned boxes are smooth: the blocks their surface crosses are trimmed to it exactly, so a ball is round (stepped: whole blocks only, where a block's centre is inside; a shape too big to round is stepped). The others are whole blocks. Without `at` it stands on the face you look at. hollow keeps a wall one block thick (thickness N: N blocks); open leaves its ends off. keep only fills air, replacing only changes what matches

### arch

a round arch you can walk through (makes blocks). Also: `archway` or `gate`.

    arch [<what it is made of (what you hold when not given)>] [size <width height depth>] [height <height>] [width <width>] [depth <depth>] [band <how thick the arch is>] [of <block>] [at <place>] [pointing <which way its top points>] [turned <angle about its axis>] [tilted <angle its top leans away>] [thickness <hollow: how thick its wall is>] [replacing <what it may replace>] [hollow|open|keep|force|stepped|static]

- the words right after it: a block (what it is made of (what you hold when not given)), may be left out
- `size` or `sized`: a size, width height depth (the keyword may be left out)
- `height`, `high` or `tall`: a number, height
- `width`, `wide` or `span`: a number, width
- `depth` or `deep`: a number, depth
- `band` or `arch thickness`: a number, how thick the arch is
- `of`, `with`, `using`, `made of` or `out of`: a block, block
- `at`, `on`, `centered on`, `centred on` or `around`: a place, place (the keyword may be left out)
- `pointing`, `along`, `lying` or `axis`: an axis, which way its top points
- `turned` or `rotated`: an angle, angle about its axis
- `tilted` or `tipped`: an angle, angle its top leans away
- `thickness`, `thick`, `wall`, `walls` or `shell`: a number, hollow: how thick its wall is
- `replacing` or `only replacing`: what blocks, what it may replace
- flag `hollow` or `empty`
- flag `open`, `no ends` or `open ends`
- flag `keep`, `keep blocks` or `only air`
- flag `force`
- flag `stepped`, `blocky` or `whole blocks`
- flag `static`, `anchored` or `pinned`

```cmd
arch of stone bricks width 9 height 8
arch of stone 7 by 6 by 2
archway of planks width 5 height 6 turned 90
```

balls, domes, cylinders, discs, cones, pyramids, prisms and turned boxes are smooth: the blocks their surface crosses are trimmed to it exactly, so a ball is round (stepped: whole blocks only, where a block's centre is inside; a shape too big to round is stepped). The others are whole blocks. Without `at` it stands on the face you look at. hollow keeps a wall one block thick (thickness N: N blocks); open leaves its ends off. keep only fills air, replacing only changes what matches

### helix

a spiral going up round an axis (makes blocks). Also: `spiral`, `coil` or `corkscrew`.

    helix [<what it is made of (what you hold when not given)>] [radius <radius (blocks)>] [height <height>] [turns <how many times round>] [tube <how thick>] [of <block>] [at <place>] [pointing <which way its top points>] [turned <angle about its axis>] [tilted <angle its top leans away>] [thickness <hollow: how thick its wall is>] [replacing <what it may replace>] [hollow|open|keep|force|stepped|static]

- the words right after it: a block (what it is made of (what you hold when not given)), may be left out
- `radius` or `r`: a number, radius (blocks) (the keyword may be left out)
- `height`, `high` or `tall`: a number, height
- `turns` or `times round`: a number, how many times round
- `tube` or `helix thickness`: a number, how thick
- `of`, `with`, `using`, `made of` or `out of`: a block, block
- `at`, `on`, `centered on`, `centred on` or `around`: a place, place (the keyword may be left out)
- `pointing`, `along`, `lying` or `axis`: an axis, which way its top points
- `turned` or `rotated`: an angle, angle about its axis
- `tilted` or `tipped`: an angle, angle its top leans away
- `thickness`, `thick`, `wall`, `walls` or `shell`: a number, hollow: how thick its wall is
- `replacing` or `only replacing`: what blocks, what it may replace
- flag `hollow` or `empty`
- flag `open`, `no ends` or `open ends`
- flag `keep`, `keep blocks` or `only air`
- flag `force`
- flag `stepped`, `blocky` or `whole blocks`
- flag `static`, `anchored` or `pinned`

```cmd
helix of gold radius 4 height 20 turns 3
spiral of glowstone radius 6 height 30
coil of copper radius 2 height 10 turns 5
```

balls, domes, cylinders, discs, cones, pyramids, prisms and turned boxes are smooth: the blocks their surface crosses are trimmed to it exactly, so a ball is round (stepped: whole blocks only, where a block's centre is inside; a shape too big to round is stepped). The others are whole blocks. Without `at` it stands on the face you look at. hollow keeps a wall one block thick (thickness N: N blocks); open leaves its ends off. keep only fills air, replacing only changes what matches

### ramp

a solid slope rising away from you (makes blocks). Also: `slope` or `wedge`.

    ramp [<what it is made of (what you hold when not given)>] [height <height>] [size <width height length>] [width <width>] [depth <length>] [of <block>] [at <place>] [pointing <which way its top points>] [turned <angle about its axis>] [tilted <angle its top leans away>] [thickness <hollow: how thick its wall is>] [replacing <what it may replace>] [hollow|open|keep|force|stepped|static]

- the words right after it: a block (what it is made of (what you hold when not given)), may be left out
- `height`, `high` or `tall`: a number, height
- `size` or `sized`: a size, width height length (the keyword may be left out)
- `width` or `wide`: a number, width
- `depth`, `length` or `deep`: a number, length
- `of`, `with`, `using`, `made of` or `out of`: a block, block
- `at`, `on`, `centered on`, `centred on` or `around`: a place, place (the keyword may be left out)
- `pointing`, `along`, `lying` or `axis`: an axis, which way its top points
- `turned` or `rotated`: an angle, angle about its axis
- `tilted` or `tipped`: an angle, angle its top leans away
- `thickness`, `thick`, `wall`, `walls` or `shell`: a number, hollow: how thick its wall is
- `replacing` or `only replacing`: what blocks, what it may replace
- flag `hollow` or `empty`
- flag `open`, `no ends` or `open ends`
- flag `keep`, `keep blocks` or `only air`
- flag `force`
- flag `stepped`, `blocky` or `whole blocks`
- flag `static`, `anchored` or `pinned`

```cmd
ramp of stone width 3 height 4 length 8
slope of grass 5 by 3 by 12
ramp of planks height 5 turned 90
```

balls, domes, cylinders, discs, cones, pyramids, prisms and turned boxes are smooth: the blocks their surface crosses are trimmed to it exactly, so a ball is round (stepped: whole blocks only, where a block's centre is inside; a shape too big to round is stepped). The others are whole blocks. Without `at` it stands on the face you look at. hollow keeps a wall one block thick (thickness N: N blocks); open leaves its ends off. keep only fills air, replacing only changes what matches

### staircase

solid steps going up away from you (makes blocks). Also: `stairway`, `steps` or `stair steps`.

    staircase [<what it is made of (what you hold when not given)>] [height <height>] [width <width>] [tread <how deep each step is>] [of <block>] [at <place>] [pointing <which way its top points>] [turned <angle about its axis>] [tilted <angle its top leans away>] [thickness <hollow: how thick its wall is>] [replacing <what it may replace>] [hollow|open|keep|force|stepped|static]

- the words right after it: a block (what it is made of (what you hold when not given)), may be left out
- `height`, `high` or `tall`: a number, height
- `width` or `wide`: a number, width
- `tread` or `step depth`: a number, how deep each step is
- `of`, `with`, `using`, `made of` or `out of`: a block, block
- `at`, `on`, `centered on`, `centred on` or `around`: a place, place (the keyword may be left out)
- `pointing`, `along`, `lying` or `axis`: an axis, which way its top points
- `turned` or `rotated`: an angle, angle about its axis
- `tilted` or `tipped`: an angle, angle its top leans away
- `thickness`, `thick`, `wall`, `walls` or `shell`: a number, hollow: how thick its wall is
- `replacing` or `only replacing`: what blocks, what it may replace
- flag `hollow` or `empty`
- flag `open`, `no ends` or `open ends`
- flag `keep`, `keep blocks` or `only air`
- flag `force`
- flag `stepped`, `blocky` or `whole blocks`
- flag `static`, `anchored` or `pinned`

```cmd
staircase of stone height 8 width 3
steps of planks height 5 tread 2
staircase of stone bricks height 10 turned 90
```

balls, domes, cylinders, discs, cones, pyramids, prisms and turned boxes are smooth: the blocks their surface crosses are trimmed to it exactly, so a ball is round (stepped: whole blocks only, where a block's centre is inside; a shape too big to round is stepped). The others are whole blocks. Without `at` it stands on the face you look at. hollow keeps a wall one block thick (thickness N: N blocks); open leaves its ends off. keep only fills air, replacing only changes what matches

### prism

a column with flat sides (6 when not given) (makes blocks). Also: `hexagon`, `octagon` or `polygon`.

    prism [<what it is made of (what you hold when not given)>] [radius <radius (blocks)>] [height <height>] [sides <how many sides>] [of <block>] [at <place>] [pointing <which way its top points>] [turned <angle about its axis>] [tilted <angle its top leans away>] [thickness <hollow: how thick its wall is>] [replacing <what it may replace>] [hollow|open|keep|force|stepped|static]

- the words right after it: a block (what it is made of (what you hold when not given)), may be left out
- `radius` or `r`: a number, radius (blocks) (the keyword may be left out)
- `height`, `high` or `tall`: a number, height
- `sides` or `sided`: a number, how many sides
- `of`, `with`, `using`, `made of` or `out of`: a block, block
- `at`, `on`, `centered on`, `centred on` or `around`: a place, place (the keyword may be left out)
- `pointing`, `along`, `lying` or `axis`: an axis, which way its top points
- `turned` or `rotated`: an angle, angle about its axis
- `tilted` or `tipped`: an angle, angle its top leans away
- `thickness`, `thick`, `wall`, `walls` or `shell`: a number, hollow: how thick its wall is
- `replacing` or `only replacing`: what blocks, what it may replace
- flag `hollow` or `empty`
- flag `open`, `no ends` or `open ends`
- flag `keep`, `keep blocks` or `only air`
- flag `force`
- flag `stepped`, `blocky` or `whole blocks`
- flag `static`, `anchored` or `pinned`

```cmd
prism of stone radius 5 height 6
prism of glass radius 4 height 10 sides 8
hexagon of basalt radius 3 height 2
```

balls, domes, cylinders, discs, cones, pyramids, prisms and turned boxes are smooth: the blocks their surface crosses are trimmed to it exactly, so a ball is round (stepped: whole blocks only, where a block's centre is inside; a shape too big to round is stepped). The others are whole blocks. Without `at` it stands on the face you look at. hollow keeps a wall one block thick (thickness N: N blocks); open leaves its ends off. keep only fills air, replacing only changes what matches

### write

letters of the game's font made of blocks, standing up, read from where you are (makes blocks). Also: `text`, `letters` or `sign text`.

    write [<what it is made of (what you hold when not given)>] text <"what it says"> [scale <how big (1: 8 blocks tall)>] [depth <how thick>] [of <block>] [at <place>] [pointing <which way its top points>] [turned <angle about its axis>] [tilted <angle its top leans away>] [thickness <hollow: how thick its wall is>] [replacing <what it may replace>] [hollow|open|keep|force|stepped|static]

- the words right after it: a block (what it is made of (what you hold when not given)), may be left out
- `text`, `saying` or `the words`: some text, "what it says" (needed) (the keyword may be left out)
- `scale` or `letter size`: a number, how big (1: 8 blocks tall)
- `depth` or `deep`: a number, how thick
- `of`, `with`, `using`, `made of` or `out of`: a block, block
- `at`, `on`, `centered on`, `centred on` or `around`: a place, place (the keyword may be left out)
- `pointing`, `along`, `lying` or `axis`: an axis, which way its top points
- `turned` or `rotated`: an angle, angle about its axis
- `tilted` or `tipped`: an angle, angle its top leans away
- `thickness`, `thick`, `wall`, `walls` or `shell`: a number, hollow: how thick its wall is
- `replacing` or `only replacing`: what blocks, what it may replace
- flag `hollow` or `empty`
- flag `open`, `no ends` or `open ends`
- flag `keep`, `keep blocks` or `only air`
- flag `force`
- flag `stepped`, `blocky` or `whole blocks`
- flag `static`, `anchored` or `pinned`

```cmd
write "Hello" with stone
write "TRIVOX" with gold at there scale 2
write "Welcome" with glowstone depth 2 turned 90
```

balls, domes, cylinders, discs, cones, pyramids, prisms and turned boxes are smooth: the blocks their surface crosses are trimmed to it exactly, so a ball is round (stepped: whole blocks only, where a block's centre is inside; a shape too big to round is stepped). The others are whole blocks. Without `at` it stands on the face you look at. hollow keeps a wall one block thick (thickness N: N blocks); open leaves its ends off. keep only fills air, replacing only changes what matches

### carve sphere

carves a ball out of what is there (into what you look at, or at a place) (removes or replaces blocks). Also: `carve ball` or `carve orb`.

    carve sphere [radius <radius (blocks)>] [diameter <diameter>] [size <diameter>] [at <place>] [pointing <which way it goes in>] [turned <angle about its axis>] [tilted <angle its top leans away>] [only <what it may carve>] [stepped|force]

- `radius` or `r`: a number, radius (blocks) (the keyword may be left out)
- `diameter`, `across` or `wide`: a number, diameter
- `size` or `sized`: a size, diameter
- `at`, `on`, `centered on`, `centred on`, `around` or `into`: a place, place (the keyword may be left out)
- `pointing`, `along`, `lying` or `axis`: an axis, which way it goes in
- `turned` or `rotated`: an angle, angle about its axis
- `tilted` or `tipped`: an angle, angle its top leans away
- `only`, `only carving` or `replacing`: what blocks, what it may carve
- flag `stepped`, `blocky` or `whole blocks`
- flag `force`

```cmd
carve sphere radius 3
carve sphere radius 5 at there
carve ball radius 2 at ~ ~-3 ~ stepped
```

smooth: the blocks its surface crosses are carved to it exactly, whatever their shape, so the hole is round (stepped: whole blocks whose centre is inside). Without `at` it goes into the block you look at, through the face you look at. only takes out only blocks that match

### carve ellipsoid

carves a stretched ball out of what is there (removes or replaces blocks). Also: `carve egg` or `carve oval`.

    carve ellipsoid [size <radii (6 4 6)>] [radius <radius (blocks)>] [at <place>] [pointing <which way it goes in>] [turned <angle about its axis>] [tilted <angle its top leans away>] [only <what it may carve>] [stepped|force]

- `size` or `sized`: a size, radii (6 4 6) (the keyword may be left out)
- `radius` or `r`: a number, radius (blocks) (the keyword may be left out)
- `at`, `on`, `centered on`, `centred on`, `around` or `into`: a place, place (the keyword may be left out)
- `pointing`, `along`, `lying` or `axis`: an axis, which way it goes in
- `turned` or `rotated`: an angle, angle about its axis
- `tilted` or `tipped`: an angle, angle its top leans away
- `only`, `only carving` or `replacing`: what blocks, what it may carve
- flag `stepped`, `blocky` or `whole blocks`
- flag `force`

```cmd
carve ellipsoid size 6 3 6
carve egg size 2 4 2 at there
```

smooth: the blocks its surface crosses are carved to it exactly, whatever their shape, so the hole is round (stepped: whole blocks whose centre is inside). Without `at` it goes into the block you look at, through the face you look at. only takes out only blocks that match

### carve dome

carves a dome into what you look at (a niche in a wall, a hollow under a hill) (removes or replaces blocks). Also: `carve hemisphere` or `carve half sphere`.

    carve dome [radius <radius (blocks)>] [diameter <diameter>] [size <diameter>] [at <place>] [pointing <which way it goes in>] [turned <angle about its axis>] [tilted <angle its top leans away>] [only <what it may carve>] [stepped|force]

- `radius` or `r`: a number, radius (blocks) (the keyword may be left out)
- `diameter`, `across` or `wide`: a number, diameter
- `size` or `sized`: a size, diameter
- `at`, `on`, `centered on`, `centred on`, `around` or `into`: a place, place (the keyword may be left out)
- `pointing`, `along`, `lying` or `axis`: an axis, which way it goes in
- `turned` or `rotated`: an angle, angle about its axis
- `tilted` or `tipped`: an angle, angle its top leans away
- `only`, `only carving` or `replacing`: what blocks, what it may carve
- flag `stepped`, `blocky` or `whole blocks`
- flag `force`

```cmd
carve dome radius 3
carve dome radius 6 at there pointing up
```

smooth: the blocks its surface crosses are carved to it exactly, whatever their shape, so the hole is round (stepped: whole blocks whose centre is inside). Without `at` it goes into the block you look at, through the face you look at. only takes out only blocks that match

### carve cylinder

carves a round hole into what you look at (a well, a tunnel) (removes or replaces blocks). Also: `carve tube`, `carve pipe`, `carve column`, `carve pillar`, `carve cyl`, `carve tunnel`, `carve well` or `carve shaft`.

    carve cylinder [radius <radius (blocks)>] [height <height>] [diameter <diameter>] [size <diameter and height>] [at <place>] [pointing <which way it goes in>] [turned <angle about its axis>] [tilted <angle its top leans away>] [only <what it may carve>] [stepped|force]

- `radius` or `r`: a number, radius (blocks) (the keyword may be left out)
- `height`, `high` or `tall`: a number, height
- `diameter`, `across` or `wide`: a number, diameter
- `size` or `sized`: a size, diameter and height
- `at`, `on`, `centered on`, `centred on`, `around` or `into`: a place, place (the keyword may be left out)
- `pointing`, `along`, `lying` or `axis`: an axis, which way it goes in
- `turned` or `rotated`: an angle, angle about its axis
- `tilted` or `tipped`: an angle, angle its top leans away
- `only`, `only carving` or `replacing`: what blocks, what it may carve
- flag `stepped`, `blocky` or `whole blocks`
- flag `force`

```cmd
carve cylinder radius 1 height 12
carve tunnel radius 2 height 20 at there pointing north
carve well radius 2 height 10
```

smooth: the blocks its surface crosses are carved to it exactly, whatever their shape, so the hole is round (stepped: whole blocks whose centre is inside). Without `at` it goes into the block you look at, through the face you look at. only takes out only blocks that match

### carve cone

carves a cone-shaped hole into what you look at (removes or replaces blocks). Also: `carve spike`.

    carve cone [radius <radius (blocks)>] [height <height>] [diameter <diameter>] [size <diameter and height>] [at <place>] [pointing <which way it goes in>] [turned <angle about its axis>] [tilted <angle its top leans away>] [only <what it may carve>] [stepped|force]

- `radius` or `r`: a number, radius (blocks) (the keyword may be left out)
- `height`, `high` or `tall`: a number, height
- `diameter`, `across` or `wide`: a number, diameter
- `size` or `sized`: a size, diameter and height
- `at`, `on`, `centered on`, `centred on`, `around` or `into`: a place, place (the keyword may be left out)
- `pointing`, `along`, `lying` or `axis`: an axis, which way it goes in
- `turned` or `rotated`: an angle, angle about its axis
- `tilted` or `tipped`: an angle, angle its top leans away
- `only`, `only carving` or `replacing`: what blocks, what it may carve
- flag `stepped`, `blocky` or `whole blocks`
- flag `force`

```cmd
carve cone radius 3 height 6
carve cone radius 4 height 8 at there pointing down
```

smooth: the blocks its surface crosses are carved to it exactly, whatever their shape, so the hole is round (stepped: whole blocks whose centre is inside). Without `at` it goes into the block you look at, through the face you look at. only takes out only blocks that match

### carve pyramid

carves a pyramid-shaped hole into what you look at (removes or replaces blocks). Also: `carve ziggurat`.

    carve pyramid [radius <radius (blocks)>] [height <height>] [size <base and height>] [at <place>] [pointing <which way it goes in>] [turned <angle about its axis>] [tilted <angle its top leans away>] [only <what it may carve>] [stepped|force]

- `radius` or `r`: a number, radius (blocks) (the keyword may be left out)
- `height`, `high` or `tall`: a number, height
- `size` or `sized`: a size, base and height
- `at`, `on`, `centered on`, `centred on`, `around` or `into`: a place, place (the keyword may be left out)
- `pointing`, `along`, `lying` or `axis`: an axis, which way it goes in
- `turned` or `rotated`: an angle, angle about its axis
- `tilted` or `tipped`: an angle, angle its top leans away
- `only`, `only carving` or `replacing`: what blocks, what it may carve
- flag `stepped`, `blocky` or `whole blocks`
- flag `force`

```cmd
carve pyramid radius 3
```

smooth: the blocks its surface crosses are carved to it exactly, whatever their shape, so the hole is round (stepped: whole blocks whose centre is inside). Without `at` it goes into the block you look at, through the face you look at. only takes out only blocks that match

### carve box

carves a box out (turned or tilted: trimmed exactly) (removes or replaces blocks). Also: `carve cuboid`, `carve block box`, `carve rectangle` or `carve room`.

    carve box [size <width height depth>] [height <height>] [width <width>] [depth <depth>] [at <place>] [pointing <which way it goes in>] [turned <angle about its axis>] [tilted <angle its top leans away>] [only <what it may carve>] [stepped|force]

- `size` or `sized`: a size, width height depth (the keyword may be left out)
- `height`, `high` or `tall`: a number, height
- `width` or `wide`: a number, width
- `depth` or `deep`: a number, depth
- `at`, `on`, `centered on`, `centred on`, `around` or `into`: a place, place (the keyword may be left out)
- `pointing`, `along`, `lying` or `axis`: an axis, which way it goes in
- `turned` or `rotated`: an angle, angle about its axis
- `tilted` or `tipped`: an angle, angle its top leans away
- `only`, `only carving` or `replacing`: what blocks, what it may carve
- flag `stepped`, `blocky` or `whole blocks`
- flag `force`

```cmd
carve box 3 by 4 by 6
carve box 5 by 3 by 5 at there turned 30
```

smooth: the blocks its surface crosses are carved to it exactly, whatever their shape, so the hole is round (stepped: whole blocks whose centre is inside). Without `at` it goes into the block you look at, through the face you look at. only takes out only blocks that match

### carve disc

carves a round slot, one block deep (removes or replaces blocks). Also: `carve disk`, `carve circle` or `carve round floor`.

    carve disc [radius <radius (blocks)>] [height <height>] [diameter <diameter>] [at <place>] [pointing <which way it goes in>] [turned <angle about its axis>] [tilted <angle its top leans away>] [only <what it may carve>] [stepped|force]

- `radius` or `r`: a number, radius (blocks) (the keyword may be left out)
- `height`, `high` or `tall`: a number, height
- `diameter`, `across` or `wide`: a number, diameter
- `at`, `on`, `centered on`, `centred on`, `around` or `into`: a place, place (the keyword may be left out)
- `pointing`, `along`, `lying` or `axis`: an axis, which way it goes in
- `turned` or `rotated`: an angle, angle about its axis
- `tilted` or `tipped`: an angle, angle its top leans away
- `only`, `only carving` or `replacing`: what blocks, what it may carve
- flag `stepped`, `blocky` or `whole blocks`
- flag `force`

```cmd
carve disc radius 3
```

smooth: the blocks its surface crosses are carved to it exactly, whatever their shape, so the hole is round (stepped: whole blocks whose centre is inside). Without `at` it goes into the block you look at, through the face you look at. only takes out only blocks that match

### carve prism

carves a hole with flat sides (6 when not given) (removes or replaces blocks). Also: `carve hexagon`, `carve octagon` or `carve polygon`.

    carve prism [radius <radius (blocks)>] [height <height>] [sides <how many sides>] [at <place>] [pointing <which way it goes in>] [turned <angle about its axis>] [tilted <angle its top leans away>] [only <what it may carve>] [stepped|force]

- `radius` or `r`: a number, radius (blocks) (the keyword may be left out)
- `height`, `high` or `tall`: a number, height
- `sides` or `sided`: a number, how many sides
- `at`, `on`, `centered on`, `centred on`, `around` or `into`: a place, place (the keyword may be left out)
- `pointing`, `along`, `lying` or `axis`: an axis, which way it goes in
- `turned` or `rotated`: an angle, angle about its axis
- `tilted` or `tipped`: an angle, angle its top leans away
- `only`, `only carving` or `replacing`: what blocks, what it may carve
- flag `stepped`, `blocky` or `whole blocks`
- flag `force`

```cmd
carve prism radius 2 height 6 sides 8
```

smooth: the blocks its surface crosses are carved to it exactly, whatever their shape, so the hole is round (stepped: whole blocks whose centre is inside). Without `at` it goes into the block you look at, through the face you look at. only takes out only blocks that match

### carve with

carves the shape of a block (any model, turned and sized as you say) out of what is there (removes or replaces blocks). Also: `carve using` or `carve out with`.

    carve with <the block whose shape cuts> [at <place (its middle)>] [turned <angle about the up axis>] [tilted <angle its top leans away from you>] [rolled <angle about the way you look>] [sized <how many times as big (across, up, along)>] [only <what it may carve>] [stepped|force]

- the words right after it: a block (the block whose shape cuts), needed
- `at`, `on`, `centered on`, `centred on`, `around` or `into`: a place, place (its middle) (the keyword may be left out)
- `turned` or `rotated`: an angle, angle about the up axis
- `tilted` or `tipped`: an angle, angle its top leans away from you
- `rolled` or `rolling`: an angle, angle about the way you look
- `sized`, `scaled` or `times`: a size, how many times as big (across, up, along)
- `only`, `only carving` or `replacing`: what blocks, what it may carve
- flag `stepped`, `blocky` or `whole blocks`
- flag `force`

```cmd
carve with sphere stone at there
carve with sphere stone at there sized 3
carve with slab stone at there tilted 30
carve with cylinder stone at there sized 2 6 2 tilted 90
```

the block's exact shape is cut out of every block it reaches, whatever their shape (stepped: whole blocks whose centre is inside). Without `at` its middle is in the block you look at

### line

a straight line of blocks from one place to another, without gaps (makes blocks). Also: `draw line` or `connect`.

    line [<from A to B>] with <block> [thickness <thickness>] [force|static]

- the words right after it: an area (from A to B), may be left out
- `with` or `of`: a block, block (needed)
- `thickness`, `thick` or `width`: a number, thickness
- flag `force`
- flag `static`, `anchored` or `pinned`

```cmd
line from here to there with stone
line from 0 40 0 to 20 60 10 with oak thickness 3
```

### curve

a smooth curve of blocks through places, one after another (makes blocks). Also: `spline`, `draw curve` or `arc through`.

    curve [<places>] [through <places (A, B, C)>] [from <start>] [to <end>] with <block> [thickness <thickness>] [force|static]

- the words right after it: a place (places), may be left out
- `through`, `via` or `along`: a place, places (A, B, C)
- `from`: a place, start
- `to`: a place, end
- `with` or `of`: a block, block (needed)
- `thickness`, `thick` or `width`: a number, thickness
- flag `force`
- flag `static`, `anchored` or `pinned`

```cmd
curve through 0 40 0, 10 48 5, 20 40 0 with stone
curve from here through there to 0 50 0 with gold thickness 2
```

### roof

a roof over an area: one slope of any pitch, or a gable (two slopes meeting at a ridge) (makes blocks). Also: `pitched roof`.

    roof <area> with <block> [pitch <how steep (degrees, 30 when not given)>] [facing <which way it falls (none: a gable)>] [thickness <blocks under its surface>] [force|static]

- the words right after it: an area (area), needed
- `with` or `of`: a block, block (needed)
- `pitch`, `slope` or `steepness`: an angle, how steep (degrees, 30 when not given)
- `facing`, `falling`, `falling toward` or `sloping toward`: a direction, which way it falls (none: a gable)
- `thickness` or `thick`: a number, blocks under its surface
- flag `force`
- flag `static`, `anchored` or `pinned`

```cmd
roof selection with slate
roof selection pitch 35 with roof tiles
roof from 0 40 0 to 12 40 8 pitch 12 facing south with oak planks thickness 2
```

Its eaves rest on top of the area's lowest blocks (pick its corners on top of the walls). Without a way it is a gable, the ridge along the longer side. Any pitch from 1 to 80 degrees: 45 is built of wedges, 26.6 (one up for two across) of half wedges, 14 or less of stacked layers, any other of turned layers (in steps of 1/256 of a turn) with blocks under them.

## Commands: Copy & transform

### copy

copies blocks (the selection when nothing is named): paste puts them somewhere else (changes no blocks). Also: `cp`.

    copy [<what blocks or area>] [skip air|force]

- the words right after it: what (blocks or an area) (what blocks or area), may be left out
- flag `skip air`, `ignore air`, `no air`, `without air` or `keep what is there`
- flag `force`

```cmd
copy selection
copy
copy all glass in selection
copy from 0 40 0 to 10 50 10
```

the copy keeps where its bottom middle was: paste at a place puts that there. Air comes along (paste clears what is in the way) unless you copy with skip air, or copy blocks of a kind

### cut

copies blocks and takes them away (paste puts them back somewhere) (removes or replaces blocks).

    cut [<what blocks or area>] [skip air|force]

- the words right after it: what (blocks or an area) (what blocks or area), may be left out
- flag `skip air`, `ignore air`, `no air`, `without air` or `keep what is there`
- flag `force`

```cmd
cut selection
cut there
cut all lanterns in selection
```

### paste

puts what was copied where you look (or at a place): turned any way, sized, in copies, or carved out (makes blocks).

    paste [at <place>] [rotated <angle>] [around <axis>] [mirrored <axis>] [sized <how many times as big (1/16 to 8)>] [copies <+N from where it was copied to here, -N steps on>] [skip air|stepped|carved|smeared|exact|force|static]

- `at`, `on` or `onto`: a place, place (the keyword may be left out)
- `rotated` or `turned`: an angle, angle
- `around` or `about`: an axis, axis
- `mirrored` or `flipped`: an axis, axis
- `sized` or `scaled`: a size, how many times as big (1/16 to 8)
- `copies`: a number, +N from where it was copied to here, -N steps on
- flag `skip air`, `ignore air`, `no air`, `without air` or `keep what is there`
- flag `stepped`, `blocky` or `whole blocks`
- flag `carved` or `carving`
- flag `smeared` or `trailing`
- flag `exact`
- flag `force`
- flag `static`, `anchored` or `pinned`

```cmd
paste
paste on there
paste at ~ ~ ~5
paste rotated 90
paste mirrored left-right skip air
paste turned 30
paste sized 2
paste turned 15 copies 6
paste carved
```

quarter turns and mirrors land cell for cell, air and command blocks too. Any other angle, a size or copies land as the Select tool stamps: every block keeps its exact turn, size and offset (stepped: one block per cell), and the copy's air stays behind. copies +N puts N copies from where it was copied up to here, sharing out the turn and size (a twisting tower); -N repeats the step from there to here N times (a spiral). carved cuts the copy's shape out of what is there

### stamp

copies blocks to a place in one go, as paste lands them (turned, sized, copies, carved), the clipboard untouched (makes blocks). Also: `stamp copy`.

    stamp [<what blocks or area>] [at <place>] [rotated <angle>] [around <axis>] [mirrored <axis>] [sized <how many times as big (1/16 to 8)>] [copies <+N from where it is to the place, -N steps on>] [skip air|stepped|carved|smeared|exact|force|static]

- the words right after it: what (blocks or an area) (what blocks or area), may be left out
- `at`, `on`, `onto` or `into`: a place, place (the keyword may be left out)
- `rotated` or `turned`: an angle, angle
- `around` or `about`: an axis, axis
- `mirrored` or `flipped`: an axis, axis
- `sized` or `scaled`: a size, how many times as big (1/16 to 8)
- `copies`: a number, +N from where it is to the place, -N steps on
- flag `skip air`, `ignore air`, `no air`, `without air` or `keep what is there`
- flag `stepped`, `blocky` or `whole blocks`
- flag `carved` or `carving`
- flag `smeared` or `trailing`
- flag `exact`
- flag `force`
- flag `static`, `anchored` or `pinned`

```cmd
stamp selection at there
stamp selection at there turned 30
stamp from 0 40 0 to 4 44 4 at 20 40 0 sized 2
stamp selection at there + 8 up turned 90 copies 8
stamp selection at there carved
```

its bottom middle goes to the place. Command blocks and mods use it to build a copy without touching anyone's clipboard (game.stamp{...})

### extrude

pushes the flat face of blocks at a place out (or pulls it in) by layers, as the Face tool does (makes blocks). Also: `extrude face`, `push face` or `pull face`.

    extrude [at <place>] [facing <which side of it (at there: the side you look at)>] [by <how many layers, 1 to 32 (below 0: pulled in)>] [with <block (not given: each cell's own)>] [edges|inside|border|copying|diagonal|overwrite|inward|static]

- `at` or `on`: a place, place (the keyword may be left out)
- `facing` or `side`: a direction, which side of it (at there: the side you look at)
- `by` or `depth`: a number, how many layers, 1 to 32 (below 0: pulled in)
- `with` or `using`: a block, block (not given: each cell's own)
- flag `edges`, `edge` or `rim`
- flag `inside` or `middle`
- flag `border` or `bordered`
- flag `copying` or `same blocks`
- flag `diagonal` or `diagonally`
- flag `overwrite` or `over everything`
- flag `inward` or `inwards`
- flag `static`, `anchored` or `pinned`

```cmd
extrude face at there by 2
extrude face at there by 3 edges with stone
pull face at there by 1
extrude face at 0 40 0 facing up by 2
push face at there by 4 border with stone overwrite
```

the face is every block joined to that one in its plane with the same side open (within 48 blocks of it), never round a corner. edges: only the cells beside an open side or a hole; inside: the rest; border: all of it and a ring a block wide round it. Pushed out, it fills only air, water and the like unless overwrite is said

### smear

copies blocks to a place and at every block of the way there, turning and sizing along it (a smear) (makes blocks). Also: `smear copy`.

    smear [<what blocks or area>] [at <place>] [rotated <angle>] [around <axis>] [mirrored <axis>] [sized <how many times as big at the end (1/16 to 8)>] [skip air|stepped|carved|exact|force|static]

- the words right after it: what (blocks or an area) (what blocks or area), may be left out
- `at`, `on`, `onto` or `into`: a place, place (the keyword may be left out)
- `rotated` or `turned`: an angle, angle
- `around` or `about`: an axis, axis
- `mirrored` or `flipped`: an axis, axis
- `sized` or `scaled`: a size, how many times as big at the end (1/16 to 8)
- flag `skip air`, `ignore air`, `no air`, `without air` or `keep what is there`
- flag `stepped`, `blocky` or `whole blocks`
- flag `carved` or `carving`
- flag `exact`
- flag `force`
- flag `static`, `anchored` or `pinned`

```cmd
smear selection at there + 10 north
smear selection at there + 12 up turned 90
smear from 0 40 0 to 2 42 2 at 20 40 0 sized 2
smear selection at there + 8 east carved
```

as many copies as the longest side of the way (256 at most), each a step further, turned and sized a step more: a twisting column, a tapering horn, or a smooth tunnel when carved. paste and stamp do the same with the flag smeared

### move

moves blocks (the selection when nothing is named) by a distance or to a place (removes or replaces blocks). Also: `shift`, `slide` or `push blocks`.

    move [<what blocks or area>] [by <how far (5 up, 3 north)>] [to <place>] [skip air|force|static]

- the words right after it: what (blocks or an area) (what blocks or area), may be left out
- `by`: a place, how far (5 up, 3 north) (the keyword may be left out)
- `to` or `onto`: a place, place
- flag `skip air`, `ignore air`, `no air`, `without air` or `keep what is there`
- flag `force`
- flag `static`, `anchored` or `pinned`

```cmd
move selection 5 up
move selection by 3 north + 2 east
move there 1 west
move selection to there
move all ice in selection 2 down
```

the selection moves with what it held. to a place: its bottom middle goes there

### clone

copies blocks a distance away, as many times as you like (the original stays) (makes blocks). Also: `duplicate` or `repeat copy`.

    clone [<what blocks or area>] [by <how far (10 east)>] [to <place>] [times <how many copies>] [times|skip air|force|static]

- the words right after it: what (blocks or an area) (what blocks or area), may be left out
- `by`: a place, how far (10 east) (the keyword may be left out)
- `to`, `at` or `onto`: a place, place
- `times`: a number, how many copies (the keyword may be left out)
- flag `times`, `time`, `x` or `copies`
- flag `skip air`, `ignore air`, `no air`, `without air` or `keep what is there`
- flag `force`
- flag `static`, `anchored` or `pinned`

```cmd
clone selection 10 east
clone selection to there
clone selection 8 north 5 times
clone there 2 up 10 times
```

### stack

repeats blocks right next to themselves, toward where you look (or a direction) (makes blocks). Also: `tile` or `array`.

    stack [<what blocks or area>] [times <how many copies>] [toward <direction>] [gap <blocks between>] [times|skip air|force|static]

- the words right after it: what (blocks or an area) (what blocks or area), may be left out
- `times`: a number, how many copies (the keyword may be left out)
- `toward`, `towards` or `going`: a direction, direction (the keyword may be left out)
- `gap`, `spacing` or `apart`: a number, blocks between
- flag `times`, `time`, `x` or `copies`
- flag `skip air`, `ignore air`, `no air`, `without air` or `keep what is there`
- flag `force`
- flag `static`, `anchored` or `pinned`

```cmd
stack selection 5
stack selection 3 up
stack selection 10 times north gap 2
```

### rotate

turns blocks (the selection when nothing is named) about their middle, clockwise seen from above (removes or replaces blocks). Also: `turn`, `spin` or `rot`.

    rotate [<what blocks or area>] [by <angle (90 when not given)>] [around <axis or place>] [pivot <place>] [clockwise|counterclockwise|half turn|skip air|force|static]

- the words right after it: what (blocks or an area) (what blocks or area), may be left out
- `by`: an angle, angle (90 when not given) (the keyword may be left out)
- `around`, `about` or `on`: a place, axis or place
- `pivot`, `centered on` or `centred on`: a place, place
- flag `clockwise`, `cw` or `right`
- flag `counterclockwise`, `anticlockwise`, `counter clockwise`, `ccw` or `left`
- flag `half turn` or `half`
- flag `skip air`, `ignore air`, `no air`, `without air` or `keep what is there`
- flag `force`
- flag `static`, `anchored` or `pinned`

```cmd
rotate selection 90
rotate selection
turn selection left
rotate selection 180 around x
rotate selection 30
rotate there 45
rotate selection 90 around there
```

quarter turns (90, 180, 270) stay on the grid and are exact: every block turns with the build. Any other angle turns it the way a grabbed thing turns: it becomes one body, drawn turned, landing on what is under it (lifted if it has to be). One block alone turns in its own cell, as the rotation pad turns it. Angles are clockwise seen from the axis's end

### tilt

tips blocks over: their top goes away from you (a negative angle: toward you) (removes or replaces blocks). Also: `pitch` or `tip`.

    tilt [<what blocks or area>] [by <angle (90 when not given)>] [around <axis or place>] [pivot <place>] [clockwise|counterclockwise|skip air|force|static]

- the words right after it: what (blocks or an area) (what blocks or area), may be left out
- `by`: an angle, angle (90 when not given) (the keyword may be left out)
- `around`, `about` or `on`: a place, axis or place
- `pivot`, `centered on` or `centred on`: a place, place
- flag `clockwise`, `cw` or `away`
- flag `counterclockwise`, `anticlockwise`, `ccw`, `toward me` or `back`
- flag `skip air`, `ignore air`, `no air`, `without air` or `keep what is there`
- flag `force`
- flag `static`, `anchored` or `pinned`

```cmd
tilt selection 90
tilt selection 15
tilt there 30 back
```

quarter turns (90, 180, 270) stay on the grid and are exact: every block turns with the build. Any other angle turns it the way a grabbed thing turns: it becomes one body, drawn turned, landing on what is under it (lifted if it has to be). One block alone turns in its own cell, as the rotation pad turns it. Angles are clockwise seen from the axis's end

### roll

rolls blocks clockwise as you see them (a negative angle or left: the other way) (removes or replaces blocks). Also: `bank`.

    roll [<what blocks or area>] [by <angle (90 when not given)>] [around <axis or place>] [pivot <place>] [clockwise|counterclockwise|skip air|force|static]

- the words right after it: what (blocks or an area) (what blocks or area), may be left out
- `by`: an angle, angle (90 when not given) (the keyword may be left out)
- `around`, `about` or `on`: a place, axis or place
- `pivot`, `centered on` or `centred on`: a place, place
- flag `clockwise`, `cw` or `right`
- flag `counterclockwise`, `anticlockwise`, `ccw` or `left`
- flag `skip air`, `ignore air`, `no air`, `without air` or `keep what is there`
- flag `force`
- flag `static`, `anchored` or `pinned`

```cmd
roll selection 90
roll there 20 left
```

quarter turns (90, 180, 270) stay on the grid and are exact: every block turns with the build. Any other angle turns it the way a grabbed thing turns: it becomes one body, drawn turned, landing on what is under it (lifted if it has to be). One block alone turns in its own cell, as the rotation pad turns it. Angles are clockwise seen from the axis's end

### mirror

mirrors blocks (the selection when nothing is named): left-right as you see them, along an axis, or a copy onto one side (removes or replaces blocks). Also: `flip` or `reflect`.

    mirror [<what blocks or area>] [along <axis>] [to <side (a mirrored copy there)>] [about <place the mirror goes through>] [copy|skip air|force|static]

- the words right after it: what (blocks or an area) (what blocks or area), may be left out
- `along` or `across`: an axis, axis (the keyword may be left out)
- `to`, `toward`, `towards` or `onto`: a direction, side (a mirrored copy there)
- `about`, `around` or `through`: a place, place the mirror goes through
- flag `copy`, `keep`, `keep original`, `both` or `double`
- flag `skip air`, `ignore air`, `no air`, `without air` or `keep what is there`
- flag `force`
- flag `static`, `anchored` or `pinned`

```cmd
mirror selection
mirror selection vertically
mirror selection along x
mirror selection to the east
flip there up-down
mirror selection north-south about here copy
```

every block is mirrored too: stairs face the other way, a mirrored block is the mirror image of its shape. to a side: a mirrored copy on that side, the original stays (build one half, mirror it to the other)

### resize

makes blocks (the selection when nothing is named) bigger or smaller, from their bottom middle (removes or replaces blocks). Also: `scale`, `stretch`, `enlarge` or `magnify`.

    resize [<what blocks or area>] [by <how many times (2, 50%, 2 1 1)>] [to <size (20, 20 10 20)>] [about <place that stays>] [times|skip air|force|static]

- the words right after it: what (blocks or an area) (what blocks or area), may be left out
- `by`: a size, how many times (2, 50%, 2 1 1) (the keyword may be left out)
- `to`: a size, size (20, 20 10 20)
- `about`, `from`, `around` or `anchored at`: a place, place that stays
- flag `times` or `x`
- flag `skip air`, `ignore air`, `no air`, `without air` or `keep what is there`
- flag `force`
- flag `static`, `anchored` or `pinned`

```cmd
scale selection 2
resize selection by 50%
resize selection to 20 10 20
stretch selection by 1 2 1
scale there 3
```

a whole number makes every block that many times bigger, exactly (a slab twice as big is a slab two blocks wide); other sizes take the nearest block, and shrinking keeps what most of the blocks were

## Commands: Scripting

### run block

runs the commands of command blocks (the one you look at, the ones in an area, or itself) (changes no blocks). Also: `run blocks`, `run command block`, `run command blocks`, `run self`, `run itself`, `run this block`, `trigger`, `activate` or `press`.

    run block [<where (a place or an area)>] [at <where>]

- the words right after it: what (blocks or an area) (where (a place or an area)), may be left out
- `at`, `of`, `on`, `in` or `inside`: an area, where (the keyword may be left out)

```cmd
run block at there
run command blocks within 10
run block at 4 40 0 then wait 1 s then run self
trigger there
```

A command block runs at most once a tick: a block that runs itself is a clock, not a freeze. Blocks running blocks more than 64 deep go on in the next tick.

### signal

sends a signal: every command block that runs on that signal runs (changes no blocks). Also: `send signal`, `broadcast` or `emit`.

    signal <name>

- the words right after it: some text (name), needed

```cmd
signal door
place command block at there running { fill from 0 40 0 to 0 42 0 with air } on signal door
```

### set commands

sets what a command block runs (the one you look at, or every one in an area) (makes blocks). Also: `set command`, `set the commands`, `program`, `give commands` or `write commands`.

    set commands [<which command block>] [at <where>] to <the commands>

- the words right after it: what (blocks or an area) (which command block), may be left out
- `at`, `of`, `on`, `in` or `inside`: an area, where (the keyword may be left out)
- `to` or `as`: { commands }, the commands (needed)

```cmd
set commands of there to { say hello }
set commands of 4 40 0 to { place lamp above self; wait 1 s; delete above self }
```

### set trigger

sets when a command block runs (makes blocks). Also: `set the trigger`, `change trigger` or `set when`.

    set trigger [<which command block>] [at <where>] to <when it runs>

- the words right after it: what (blocks or an area) (which command block), may be left out
- `at`, `of`, `on`, `in` or `inside`: an area, where (the keyword may be left out)
- `to` or `as`: when it runs (needed)

```cmd
set trigger of there to every 2 s
set trigger of there to when a player is near 5
set trigger of there to when stepped on
set trigger of there to on signal door
set trigger of there to manually
```

Triggers: manually (only when something runs it), every <time>, when a player is near <blocks>, while a player is near <blocks> [every <time>], when stepped on, when touched, on load, when a neighbour changes, on signal <name>.

### enable

lets a command block run again (makes blocks). Also: `switch on` or `unpause block`.

    enable [<which command block>] [at <where>]

- the words right after it: what (blocks or an area) (which command block), may be left out
- `at`, `of`, `on`, `in` or `inside`: an area, where (the keyword may be left out)

```cmd
enable there
enable command blocks within 20
```

### disable

stops a command block from running (until it is enabled) (makes blocks). Also: `switch off` or `pause block`.

    disable [<which command block>] [at <where>]

- the words right after it: what (blocks or an area) (which command block), may be left out
- `at`, `of`, `on`, `in` or `inside`: an area, where (the keyword may be left out)

```cmd
disable there
disable command blocks in selection
```

### output

shows what a command block runs, when, and what it said last (clear output empties it) (changes no blocks). Also: `log`, `show output`, `show log`, `read output`, `read log`, `show commands`, `read commands`, `clear output` or `clear log`.

    output [<which command block>] [at <where>]

- the words right after it: what (blocks or an area) (which command block), may be left out
- `at`, `of`, `on`, `in` or `inside`: an area, where (the keyword may be left out)

```cmd
output of there
show commands of 4 40 0
clear output of there
```

### for each

runs commands once for each place, player, cell of an area or number, with a $variable set to it (changes no blocks). Also: `foreach`, `for every`, `for all` or `for`.

    for each <$name> [in <places, players or an area>] [from <first number>] [to <last number>] [step <step>] do <{ commands }>

- the words right after it: a $variable ($name), needed
- `in`, `of`, `among`, `over` or `across`: what (blocks or an area), places, players or an area
- `from`: a number, first number
- `to`, `through`, `up to` or `down to`: a number, last number
- `step`, `by` or `every`: a number, step
- `do`: { commands } (needed) (the keyword may be left out)

```cmd
for each $p in everyone { place glass under $p }
for each $i from 1 to 10 { place stone at there + $i up }
for each $c in tnt within 20 { place glass above $c }
for each $x from 0 to 30 step 5 { say $x }
```

In an area it takes every cell (100,000 at most); with ice within 10, only the cells that are ice. The $variable has its old value again afterwards.

### define

makes a command of your own: its name, its $values, then what it does in { } (changes no blocks). Also: `def`, `teach` or `new command`.

    define <name> do <{ commands }>

- the words right after it: a word (name), needed
- `do`: { commands } (needed) (the keyword may be left out)

```cmd
define tower $h { cylinder of stone radius 3 height $h at there; dome of glass radius 3 at there + $h up }
define lamp { place lamp_warm at there }
define spire($h, $what) { fill from there to there + $h up with $what }
define stone_wall $h do { fill from there to there + 9 east + $h up with stone }
```

Then /tower 20 runs it, with $h = 20. A name is one word, and it may have _ or - in it (stone_wall, big-tree): they are the same in names, so stone_wall and stone-wall are one command. Definitions are saved with the world; undefine forgets one and definitions lists them.

### alias

a short name for words: what you type after it is added to them (changes no blocks).

    alias <name> as <the words>

- the words right after it: a word (name), needed
- `as`, `=`, `means`, `for` or `is`: { commands }, the words (needed) (the keyword may be left out)

```cmd
alias ss = sphere of stone
alias day = time noon
alias home { tp me to spawn; say home }
```

With alias ss = sphere of stone, /ss radius 5 runs sphere of stone radius 5.

### undefine

forgets a command you defined (or all of them) (changes no blocks). Also: `undef`, `forget` or `unalias`.

    undefine <name>

- the words right after it: a word (name), needed

```cmd
undefine tower
undefine all
```

### definitions

lists the commands this world was taught (define, alias) (changes no blocks). Also: `defined`, `aliases` or `my commands`.

    definitions


```cmd
definitions
```

### whenever

a behaviour the world runs by itself from now on, whenever something happens (changes no blocks).

    whenever <what happens> do <{ commands }>

- the words right after it: some text (what happens), needed
- `do`: { commands } (needed) (the keyword may be left out)

```cmd
whenever i walk on water { place ice at $block }
whenever someone enters zone home { explode at zone home }
whenever i see stone { paint $blocks with red }
whenever someone breaks diamond ore in zone mine { tell $player not here }
whenever @bob says hello { say hi bob }
whenever every 10 s { time add 1 hour } named clock
whenever time is night { say good night }
```

What happens: [who] steps on / walks on <blocks>, enters / leaves <area or zone>, sees <blocks> [within <n>], looks at <blocks>, breaks / places <blocks>, says <words>, joins, quits; or every <time>; or any condition (it runs each time it becomes true). Who: i or me (you), @name, someone (anyone: the same as nothing). After it: in <area> (only there), every <time> (how often sees and conditions look), named <name>. In its commands, me, here and there are the player who set it off, and $player, $block, $blocks (all it saw), $where (their feet) and $message (what they said) hold what happened. Behaviours are saved with the world: behaviours lists them, unhook stops one.

### behaviours

lists the behaviours the world runs by itself (whenever) (changes no blocks). Also: `behaviors` or `hooks`.

    behaviours


```cmd
behaviours
```

### unhook

stops a behaviour (by its name or number, or all) (changes no blocks). Also: `forget behaviour` or `forget behavior`.

    unhook <name or number>

- the words right after it: some text (name or number), needed

```cmd
unhook 2
unhook clock
unhook all
```

### lua

runs Lua in the mods' state, with all a mod can do (the host only) (changes no blocks).

    lua <Lua code>

- the words right after it: some text (Lua code), needed

```cmd
lua print(game.time())
lua for i = 1, 3 do game.run('place stone at 0 ' .. (60 + i) .. ' 0') end
```

What print() prints comes back. The functions mods have (game.*) are all there; see the modding guide.

### let

keeps a value in a $variable: a number, place, area, block, kind of block, players or text (changes no blocks). Also: `set var`, `var` or `variable`.

    let <$name> to <value>

- the words right after it: a $variable ($name), needed
- `to`, `be`, `as`, `equal to`, `equals` or `is`: a value, value (needed)

```cmd
let $x = 5
set $x to $x + 1
$h += 2
let $spot = there
let $wall = from ~ ~ ~ to ~10 ~5 ~
let $glass = green glass pane
```

### global

a $variable every player and command block shares (changes no blocks).

    global <$name> to <value>

- the words right after it: a $variable ($name), needed
- `to`, `be`, `as`, `equal to`, `equals` or `is`: a value, value (needed)

```cmd
global $score = 0
```

### if

runs commands only when something is true (changes no blocks). Also: `when`.

    if <condition> do <{ commands }> [else <{ commands }>]

- the words right after it: a condition (condition), needed
- `do`: { commands } (needed) (the keyword may be left out)
- `else` or `otherwise`: { commands }

```cmd
if there is ice under me then say cold
if $x > 3 { say big } else { say small }
if time is night then time noon
if @bob is flying then tell @bob land please
```

### unless

runs commands only when something is not true (changes no blocks).

    unless <condition> do <{ commands }> [else <{ commands }>]

- the words right after it: a condition (condition), needed
- `do`: { commands } (needed) (the keyword may be left out)
- `else` or `otherwise`: { commands }

```cmd
unless there is air under me then say standing
```

### repeat

runs commands a number of times, while something is true, or forever (changes no blocks). Also: `loop`.

    repeat [<how many times>] do <{ commands }> [while <condition>] [until <condition>] [times|forever]

- the words right after it: a number (how many times), may be left out
- `do`: { commands } (needed) (the keyword may be left out)
- `while`: a condition, condition
- `until`: a condition, condition
- flag `times`, `time` or `x`
- flag `forever`

```cmd
repeat 5 times { place stone at there + $i up; $i += 1 }
repeat while $x < 10 { $x += 1 }
repeat 10 times then place glass above there
```

### do

runs a group of commands (a { ... } alone does the same) (changes no blocks). Also: `begin`.

    do <{ commands }>

- the words right after it: { commands }, needed

```cmd
do { say one; say two }
```

### run

runs commands from a { group } or a text (with $variables filled in) (changes no blocks). Also: `execute` or `exec`.

    run <{ commands } or text>

- the words right after it: { commands } ({ commands } or text), needed

```cmd
run { say hi; fly on }
run "place $block at there"
```

### wait

waits before the next command (changes no blocks). Also: `sleep` or `pause`.

    wait <time>

- the words right after it: how long (time), needed

```cmd
wait 2 s
say 3; wait 1s; say 2; wait 1s; say 1
```

### after

runs commands later, while the next ones go on now (changes no blocks). Also: `later`.

    after <time> do <{ commands }>

- the words right after it: how long (time), needed
- `do`: { commands } (needed) (the keyword may be left out)

```cmd
after 5 s { say boom }
after 1 min then time night
```

### every

runs commands again and again in the background (tasks lists them, stop task N stops one) (changes no blocks).

    every <time> do <{ commands }> [for <time>] [until <condition>] [while <condition>]

- the words right after it: how long (time), needed
- `do`: { commands } (needed) (the keyword may be left out)
- `for`: how long, time
- `until`: a condition, condition
- `while`: a condition, condition

```cmd
every 1 s { place glass at there }
every 2 s for 1 min { time add 1 hour }
every 0.5 s until there is no tnt within 10 { say tick }
```

### tasks

lists commands running in the background (changes no blocks).

    tasks


```cmd
tasks
```

### stop

stops here (the rest of these commands do not run), or stops background tasks (changes no blocks). Also: `end`, `exit`, `return` or `halt`.

    stop [<task 3, all tasks>]

- the words right after it: some text (task 3, all tasks), may be left out

```cmd
if $x > 9 then stop
stop task 3
stop all tasks
```

## Commands: Player & world

### rule

turns a rule of the world on or off (sand falls, liquids flow, gas rises, fire burns, explosives, command blocks, time passes, survival building) (changes no blocks). Also: `gamerule` or `set rule`.

    rule <rule and on/off>

- the words right after it: some text (rule and on/off), needed

```cmd
rule fire burns off
rule liquids flow off
rule explosives off
rule sand falls on
rule time passes
```

Rules are saved with the world. A rule alone says whether it is on.

### building

survival or creative building: in survival every build tool is there, limited in reach (15 voxels away, 32 a side, 1024 blocks and 8 copies at once) (changes no blocks). Also: `set building` or `building mode`.

    building [<survival or creative>]

- the words right after it: some text (survival or creative), may be left out

```cmd
building survival
building creative
building
```

The same as rule survival building on|off, and the World tab's switch. It is the world's: saved with it, and in a shared game the host's, who checks everyone's building.

### rules

lists the rules of this world and whether each is on (changes no blocks). Also: `gamerules`.

    rules


```cmd
rules
```

### spawnpoint

sets where new players start (and where tp me to spawn goes) (changes no blocks). Also: `set spawn`, `setspawn` or `spawn here`.

    spawnpoint [<where>] [at <where>]

- the words right after it: a place (where), may be left out
- `at`: a place, where

```cmd
spawnpoint
spawnpoint at there
```

### there distance

how far `there` is while you look at the sky (there 10 away is always 10 along your look) (changes no blocks). Also: `sky distance`.

    there distance [<blocks>]

- the words right after it: a number (blocks), may be left out

```cmd
there distance 30
place stone at there 8 away
```

### tp

moves you (or players) to a place, on top of what is there (changes no blocks). Also: `teleport`, `go`, `goto`, `go to` or `warp`.

    tp [<who>] [to <place>]

- the words right after it: who, may be left out
- `to` or `onto`: a place, place (the keyword may be left out)

```cmd
tp there
tp to 0 40 0
tp @bob to me
tp everyone to spawn
go to there + 10 up
```

### give

puts a block in a hotbar slot (the selected one, or slot 1 to 9) (makes blocks). Also: `get`.

    give <block> [to <who>] [slot <1 to 9>]

- the words right after it: a block (block), needed
- `to` or `for`: who (the keyword may be left out)
- `slot`, `in slot` or `into slot`: a number, 1 to 9

```cmd
give ice to me
give oak stairs slot 3
give stone and moss veins 30% slab to @bob
```

### fly

turns flying on or off (changes no blocks). Also: `flying`.

    fly [<on or off>] [for <who>]

- the words right after it: on or off, may be left out
- `for`: who (the keyword may be left out)

```cmd
fly
fly on
fly off for everyone
```

### look

turns you to look a way or at a place (changes no blocks). Also: `face`, `look at`, `look toward`, `look towards` or `turn to`.

    look [<direction or place>] [at <place>]

- the words right after it: a place (direction or place), may be left out
- `at`, `toward` or `towards`: a place, place

```cmd
look north
look at spawn
look at @bob
look up
```

### time

tells or sets the time of day (or stops and starts it) (changes no blocks). Also: `clock` or `set time`.

    time [<noon, 6:30, 18, add 2 hours, stop, start>]

- the words right after it: some text (noon, 6:30, 18, add 2 hours, stop, start), may be left out

```cmd
time
time noon
set time to 6:30
time add 2 hours
time stop
```

### say

says something to everyone ($variables in it are filled in) (changes no blocks). Also: `broadcast`, `shout` or `announce`.

    say <text>

- the words right after it: some text (text), needed

```cmd
say hello
say "the score is $score"
```

### print

shows a line to whoever ran it (changes no blocks). Also: `echo` or `log`.

    print <text>

- the words right after it: some text (text), needed

```cmd
print $x
echo done
```

### tell

says something to some players only (changes no blocks). Also: `msg`, `whisper` or `message`.

    tell <who> <text>

- the words right after it: who, needed
- (no keyword): some text, text (needed)

```cmd
tell @bob meet me at spawn
tell everyone the build is done
```

### toast

shows a message on your screen for a moment (changes no blocks). Also: `title`, `notify` or `popup`.

    toast <text>

- the words right after it: some text (text), needed

```cmd
toast Ready!
```

### undo

takes back what your last command (or the last few) changed (changes no blocks).

    undo [<how many>]

- the words right after it: a number (how many), may be left out

```cmd
undo
undo 3
```

### redo

does again what undo took back (changes no blocks).

    redo [<how many>]

- the words right after it: a number (how many), may be left out

```cmd
redo
```

### history

what undo can take back (changes no blocks).

    history


```cmd
history
```

### cancel

stops your commands that are still running (a big fill, a wait, a repeating task) (changes no blocks). Also: `abort`.

    cancel


```cmd
cancel
```

### save

saves the world now (changes no blocks).

    save


```cmd
save
```

## Commands: Nature

### smooth

smooths the ground of an area, with slopes against the steps that are left (removes or replaces blocks). Also: `soften` or `smoothen`.

    smooth [<area>] [times <how many times>] [blocky|force]

- the words right after it: an area (area), may be left out
- `times`, `passes` or `strength`: a number, how many times
- flag `blocky` or `no slopes`
- flag `force`

```cmd
smooth selection
smooth around me radius 12 times 3
smooth selection blocky
```

Each column keeps what it is made of (grass stays on top), and what stood on the ground moves with it.

### raise

raises the ground of an area (makes blocks). Also: `raise ground` or `lift ground`.

    raise [<area>] [by <how many blocks>] [force|static]

- the words right after it: an area (area), may be left out
- `by`: a number, how many blocks (the keyword may be left out)
- flag `force`
- flag `static`, `anchored` or `pinned`

```cmd
raise selection by 3
raise around me radius 6 by 2
```

### lower

lowers the ground of an area (removes or replaces blocks). Also: `lower ground` or `sink`.

    lower [<area>] [by <how many blocks>] [force]

- the words right after it: an area (area), may be left out
- `by`: a number, how many blocks (the keyword may be left out)
- flag `force`

```cmd
lower selection by 2
lower around there radius 5 by 1
```

### flatten

makes the ground of an area flat (at the height most of it has, or at a place's height) (removes or replaces blocks). Also: `level` or `even out`.

    flatten [<area>] [at <at the height of>] [force]

- the words right after it: an area (area), may be left out
- `at` or `to`: a place, at the height of
- flag `force`

```cmd
flatten selection
flatten around me radius 10 at here
flatten selection to 0 40 0
```

### roughen

makes the ground of an area uneven, as nature does (removes or replaces blocks). Also: `bumpy` or `add noise`.

    roughen [<area>] [by <how many blocks up and down>] [scale <how wide its bumps are>] [seed <seed>] [slopes|force]

- the words right after it: an area (area), may be left out
- `by`: a number, how many blocks up and down (the keyword may be left out)
- `scale` or `size`: a number, how wide its bumps are
- `seed`: a number, seed
- flag `slopes`
- flag `force`

```cmd
roughen selection by 3
roughen around me radius 20 by 4 scale 12 slopes
```

### hill

a rounded hill rising from the ground (radius, height, and what it is made of) (makes blocks). Also: `mound` or `raise hill`.

    hill [<where>] [at <where>] [radius <radius>] [height <height>] [of <block>] [blocky|force|static]

- the words right after it: a place (where), may be left out
- `at` or `on`: a place, where
- `radius` or `wide`: a number, radius
- `height`, `high` or `tall`: a number, height
- `of`, `with` or `made of`: a block, block
- flag `blocky`
- flag `force`
- flag `static`, `anchored` or `pinned`

```cmd
hill at there radius 15 height 10
hill at there radius 8 height 5 of sand
```

### crater

a bowl dug into the ground, with a low rim round it (removes or replaces blocks). Also: `dig crater` or `pit`.

    crater [<where>] [at <where>] [radius <radius>] [depth <depth>] [blocky|force]

- the words right after it: a place (where), may be left out
- `at` or `on`: a place, where
- `radius` or `wide`: a number, radius
- `depth` or `deep`: a number, depth
- flag `blocky`
- flag `force`

```cmd
crater at there radius 10 depth 6
```

### cover

lays a block on everything open to the sky (snow on the selection, moss on stone) (makes blocks). Also: `overlay`, `coat` or `blanket`.

    cover [<what blocks or area>] with <block> [depth <how deep>] [force|static]

- the words right after it: what (blocks or an area) (what blocks or area), may be left out
- `with` or `in`: a block, block (needed)
- `depth` or `thick`: a number, how deep
- flag `force`
- flag `static`, `anchored` or `pinned`

```cmd
cover selection with snow
cover stone within 10 with moss carpet
cover selection with sand depth 2
```

### scatter

puts a block here and there on top of what matches (a chance per cell) (makes blocks). Also: `sprinkle`, `strew` or `dot`.

    scatter <block> [on <on what>] [in <area>] [chance <chance (%)>] [seed <seed>] [force|static]

- the words right after it: a block (block), needed
- `on`, `onto` or `over`: what blocks, on what
- `in`, `within` or `across`: an area, area
- `chance`, `at` or `density`: a number, chance (%) (the keyword may be left out)
- `seed`: a number, seed
- flag `force`
- flag `static`, `anchored` or `pinned`

```cmd
scatter tuft of plant grass on grass in selection 20%
scatter red flower tuft on grass in selection chance 5%
scatter 50% pebbles of stone, 50% pebbles of gravel on dirt in selection 10%
```

### naturalize

makes the solid ground of an area as nature has it: grass on top, dirt under it, stone deeper (removes or replaces blocks). Also: `naturalise` or `make natural`.

    naturalize [<area>] [depth <how deep the dirt goes>] [force]

- the words right after it: an area (area), may be left out
- `depth`: a number, how deep the dirt goes
- flag `force`

```cmd
naturalize selection
naturalize around me radius 10 depth 4
```

### flood

fills the open space joined to a place with water, up to that place's height (a basin, a pit) (makes blocks). Also: `fill water`.

    flood [<where>] [at <where>] [with <liquid>] [within <how far it may spread>] [force|static]

- the words right after it: a place (where), may be left out
- `at`: a place, where
- `with`: a block, liquid
- `within` or `reach`: a number, how far it may spread
- flag `force`
- flag `static`, `anchored` or `pinned`

```cmd
flood at there
flood at there with lava within 20
```

It never goes above the place, and if the water would run away (no edge within its reach) it says so and does nothing.

### drain

takes away water, lava and other liquids in an area (removes or replaces blocks). Also: `dry` or `dry up`.

    drain [<what liquids or area>] [in <area>] [force]

- the words right after it: what (blocks or an area) (what liquids or area), may be left out
- `in`: an area, area
- flag `force`

```cmd
drain selection
drain water within 20
drain lava in selection
```

### ignite

sets things on fire: explosives go off, anything else gets fire on top (makes blocks). Also: `light`, `set fire`, `set on fire` or `burn`.

    ignite [<what or where>] [in <area>] [at <what is at a place>] [force|static]

- the words right after it: what (blocks or an area) (what or where), may be left out
- `in`: an area, area
- `at`: a place, what is at a place
- flag `force`
- flag `static`, `anchored` or `pinned`

```cmd
ignite there
ignite at 0 40 0
ignite tnt within 20
ignite leaves in selection
```

### extinguish

puts fires out (removes or replaces blocks). Also: `put out` or `douse`.

    extinguish [<area>]

- the words right after it: an area (area), may be left out

```cmd
extinguish around me radius 20
extinguish selection
```

### explode

a blast at a place, as strong as that many blocks of TNT (or explosives that match go off now) (removes or replaces blocks). Also: `blow up`, `detonate` or `boom`.

    explode [<where, or what explosives>] [at <where>] [power <blocks of TNT>]

- the words right after it: what (blocks or an area) (where, or what explosives), may be left out
- `at`: a place, where
- `power`, `strength` or `size`: a number, blocks of TNT

```cmd
explode at there
explode at there power 100
explode tnt within 30
```

It cannot be undone. rule explosives off stops every blast.

### nuke

a nuclear blast at a place: far stronger, and it sets what it reaches on fire (removes or replaces blocks). Also: `nuclear blast`.

    nuke [<where>] [at <where>] [power <blocks of nuclear>]

- the words right after it: a place (where), may be left out
- `at`: a place, where
- `power`, `strength` or `size`: a number, blocks of nuclear

```cmd
nuke at there
nuke at 0 40 300 power 20
```

### drop

blocks come loose and fall, as one piece (grab it to carry it) (removes or replaces blocks). Also: `let fall`, `loosen` or `detach`.

    drop [<what or where>] [in <area>] [force]

- the words right after it: what (blocks or an area) (what or where), may be left out
- `in`: an area, area
- flag `force`

```cmd
drop selection
drop there
drop glass within 6
```

### launch

blocks come loose and fly off as one piece (up, or a way you name, at a speed) (removes or replaces blocks). Also: `throw`, `fling` or `hurl`.

    launch [<what or where>] [in <area>] [toward <which way>] [speed <blocks a second>] [force]

- the words right after it: what (blocks or an area) (what or where), may be left out
- `in`: an area, area
- `toward`, `towards`, `to the` or `going`: a direction, which way (the keyword may be left out)
- `speed`, `at` or `fast`: a number, blocks a second
- flag `force`

```cmd
launch selection up speed 30
launch there north
throw glass within 5 up
```

### erode

wears away blocks that are open to the air on many sides (a ruin, a weathered rock) (removes or replaces blocks). Also: `wear away` or `weather`.

    erode [<what blocks or area>] [in <area>] [times <how many times>] [sides <open sides it takes (1 to 6, 3)>] [force]

- the words right after it: what (blocks or an area) (what blocks or area), may be left out
- `in`: an area, area
- `times` or `passes`: a number, how many times
- `sides`: a number, open sides it takes (1 to 6, 3)
- flag `force`

```cmd
erode selection
erode stone in selection times 2 sides 4
```

### dilate

blocks grow into the air next to them (each pass one block) (makes blocks). Also: `swell`, `thicken all` or `grow blocks`.

    dilate [<what blocks or area>] [in <area>] [times <how many blocks>] [force|static]

- the words right after it: what (blocks or an area) (what blocks or area), may be left out
- `in`: an area, area
- `times` or `by`: a number, how many blocks
- flag `force`
- flag `static`, `anchored` or `pinned`

```cmd
dilate stone in selection
dilate glass within 5 by 2
```

### hollow

takes out the inside of what is solid, leaving a shell (removes or replaces blocks). Also: `hollow out` or `empty out`.

    hollow [<what blocks or area>] [in <area>] [thickness <shell thickness>] [force]

- the words right after it: what (blocks or an area) (what blocks or area), may be left out
- `in`: an area, area
- `thickness`, `thick` or `walls`: a number, shell thickness
- flag `force`

```cmd
hollow selection
hollow stone in selection thickness 2
```

## Commands: Selection

### expand

makes the selection bigger on every side, or one way (changes no blocks). Also: `expand selection`, `grow selection` or `outset`.

    expand [<by how many blocks>] [by <blocks>] [toward <which way>] [selection]

- the words right after it: a number (by how many blocks), may be left out
- `by`: a number, blocks
- `toward`, `towards`, `to the` or `going`: a direction, which way (the keyword may be left out)
- flag `selection`

```cmd
expand selection by 2
expand 5 up
expand selection 3 north
```

### contract

makes the selection smaller on every side, or one way (changes no blocks). Also: `contract selection`, `shrink selection` or `inset`.

    contract [<by how many blocks>] [by <blocks>] [toward <which way>] [selection]

- the words right after it: a number (by how many blocks), may be left out
- `by`: a number, blocks
- `toward`, `towards`, `from the` or `going`: a direction, which way (the keyword may be left out)
- flag `selection`

```cmd
contract selection by 1
contract 2 down
```

### select

selects an area (other commands use it: fill selection, delete ice in selection) (changes no blocks). Also: `sel` or `mark`.

    select <area>

- the words right after it: an area (area), needed

```cmd
select from 0 40 0 to 10 50 10
select there
select around me radius 8
```

### pos1

sets the selection's first corner (the block you look at, or a place) (changes no blocks). Also: `corner1`, `first corner` or `point1`.

    pos1 [<place>]

- the words right after it: a place (place), may be left out

```cmd
pos1
pos1 here
pos1 0 40 0
```

### pos2

sets the selection's second corner (changes no blocks). Also: `corner2`, `second corner` or `point2`.

    pos2 [<place>]

- the words right after it: a place (place), may be left out

```cmd
pos2
pos2 there + 5 up
```

### deselect

forgets the selection (changes no blocks). Also: `unselect`, `select none` or `forget selection`.

    deselect


```cmd
deselect
```

## Commands: Info

### biome

says which biome a place is in (changes no blocks). Also: `what biome`.

    biome [<where>] [at <where>]

- the words right after it: a place (where), may be left out
- `at`: a place, where

```cmd
biome
biome at there
```

### zone

gives an area of any shape a name the world keeps (zones inside zones: part of), or tells about one (changes no blocks). Also: `name area`.

    zone <name> [is <area>] [part of <zone>] [about <what it is>]

- the words right after it: a word (name), needed
- `is`, `are`, `=`, `covers` or `as`: an area, area
- `part of`, `inside zone` or `in zone`: a word, zone
- `about`, `described as` or `note`: some text, what it is

```cmd
zone castle is selection about the old castle
zone tower is cylinder at 10 60 4 radius 4 height 20 part of castle
zone castle
fill zone tower with glass
```

Use a zone wherever an area goes (zone castle), or a place (its middle: tp me to zone castle). Areas that depend on what is where (all ice within 20) keep the cells they hold when the zone is made. Saved with the world.

### zones

lists the zones, those inside others under them (changes no blocks).

    zones


```cmd
zones
```

### unzone

forgets a zone (or all) (changes no blocks). Also: `forget zone`.

    unzone <name>

- the words right after it: a word (name), needed

```cmd
unzone castle
unzone all
```

### mark

gives one place a name the world keeps (nothing shows it: mark gate is a place for commands) (changes no blocks). Also: `name place`.

    mark <name> [at <place>] [about <what it is>]

- the words right after it: a word (name), needed
- `at`, `is` or `=`: a place, place (the keyword may be left out)
- `about` or `note`: some text, what it is

```cmd
mark gate at there
mark well at 10 64 -3 about the village well
tp me to mark gate
```

### marks

lists the marks and how far each is (changes no blocks).

    marks


```cmd
marks
```

### unmark

forgets a mark (or all) (changes no blocks). Also: `forget mark`.

    unmark <name>

- the words right after it: a word (name), needed

```cmd
unmark gate
```

### shape of

the exact shape of what is in an area: each kind of block as boxes of cells, and parts of cells in 16ths (changes no blocks). Also: `geometry` or `exact shape`.

    shape of of <area or blocks>

- `of`: what (blocks or an area), area or blocks (needed) (the keyword may be left out)

```cmd
shape of zone tower
shape of stone in selection
shape of connected from there
```

### scan

what kinds of block an area holds: how many, where each kind lies, how high (changes no blocks). Also: `survey`.

    scan of <area or blocks>

- `of`: what (blocks or an area), area or blocks (needed) (the keyword may be left out)

```cmd
scan around me radius 20
scan zone castle
scan stone in chunk
```

### slice

one layer of an area as letters (each letter a kind of block) (changes no blocks). Also: `cut view` or `cross section`.

    slice of <area> [at y <height>] [at x <x>] [at z <z>]

- `of`: what (blocks or an area), area (needed) (the keyword may be left out)
- `at y`, `at height` or `at level`: a number, height
- `at x`: a number, x
- `at z`: a number, z

```cmd
slice zone house at y 65
slice selection at x 10
```

### map

an area from above as letters: what is on top of each column, and how high (changes no blocks). Also: `top view`.

    map of <area>

- `of`: what (blocks or an area), area (needed) (the keyword may be left out)

```cmd
map around me radius 20
map of zone village
```

### picture

takes a picture of the world where every pixel is known (which block, where, how far), saved as a PNG (changes no blocks). Also: `photo`, `snapshot`, `take picture` or `take a picture`.

    picture [of <area to show whole>] [from <place>] [at <place>] [looking <direction>] [size <width by height>] [fov <degrees>] [showing <blocks>] [named <name>] [from above]

- `of`: an area, area to show whole
- `from`: a place, place
- `at`, `looking at`, `toward` or `towards`: a place, place
- `looking` or `facing`: a direction, direction
- `size`: a size, width by height
- `fov` or `field of view`: a number, degrees
- `showing` or `highlighting`: what blocks, blocks
- `named` or `called`: a word, name
- flag `from above`, `top down` or `overhead`

```cmd
picture
picture of zone castle named castle
picture of selection from above
picture from mark hill at zone tower size 320 by 180
picture showing stone
```

Then: highlight <what> in picture <name> colours the pixels that show something and says where they are; read picture <name> gives it as letters; pixel <x> <y> of picture <name> tells what one pixel shows.

### highlight

colours the pixels of a picture that show something, and says where they are (patches, nearest blocks) (changes no blocks). Also: `colour pixels` or `color pixels`.

    highlight <what [in picture <name>] [as <colour>]>

- the words right after it: some text (what [in picture <name>] [as <colour>]), needed

```cmd
highlight stone in picture castle as red
highlight sky
highlight edges
highlight nearer than 10
highlight colour #c03020 within 50
highlight zone tower in picture 2
highlight above y 80
```

### read picture

a picture as letters (each letter a kind of block; # highlighted) (changes no blocks). Also: `describe picture` or `picture letters`.

    read picture [<picture name>]

- the words right after it: some text (picture name), may be left out

```cmd
read picture castle
read picture
```

### pixel

what one pixel of a picture shows: the block, its cell and side, how far, its colour (changes no blocks).

    pixel <x y [of picture <name>]>

- the words right after it: some text (x y [of picture <name>]), needed

```cmd
pixel 80 45
pixel 10 20 of picture castle
```

### inspect

tells what a block is and the command that makes it (changes no blocks). Also: `what`, `info`, `what is`, `whats` or `identify`.

    inspect [<place>]

- the words right after it: a place (place), may be left out

```cmd
inspect
what is there
inspect under me
```

### count

counts blocks of a kind (or all blocks in an area); $count keeps the number (changes no blocks). Also: `how many`.

    count <what blocks or area> [in <area>]

- the words right after it: what (blocks or an area) (what blocks or area), needed
- `in` or `inside`: an area, area (the keyword may be left out)

```cmd
count ice
count glowing in selection
count selection
```

### find

finds the nearest block of a kind (within 64 blocks); $found keeps where (changes no blocks). Also: `locate`, `where is` or `search`.

    find <what blocks> [in <area>]

- the words right after it: what blocks, needed
- `in` or `inside`: an area, area (the keyword may be left out)

```cmd
find tnt
where is the nearest lamp
find ice within 200
```

### measure

measures the distance between two places (from you when only one is given) (changes no blocks). Also: `distance` or `how far`.

    measure [<place>] [from <place>] [to <place>]

- the words right after it: a place (place), may be left out
- `from`: a place, place
- `to` or `is`: a place, place

```cmd
measure there
measure from spawn to me
how far is @bob
```

### where

tells where you (or a player) are, and which way you face (changes no blocks). Also: `where am i`, `pos`, `position`, `coords`, `coordinates` or `whereami`.

    where [<player>]

- the words right after it: who (player), may be left out

```cmd
where am i
where @bob
```

### list

lists textures, models, mixes, players, commands, variables, aliases or tasks (changes no blocks). Also: `show list`.

    list <textures, models, mixes, players, commands, variables, aliases or tasks>

- the words right after it: a word (textures, models, mixes, players, commands, variables, aliases or tasks), needed

```cmd
list textures
list models
list mixes
list variables
```

### help

how commands work, or how one command works (changes no blocks). Also: `commands` or `how`.

    help [<command>]

- the words right after it: a word (command), may be left out

```cmd
help
help fill
help areas
```

help <command> explains a command; help <topic> names the lesson about it.

### tutorial

opens the tutorials (the pause menu's Tutorials tab), at a lesson (changes no blocks). Also: `tutorials`, `lesson`, `lessons` or `learn`.

    tutorial [<lesson or command>]

- the words right after it: some text (lesson or command), may be left out

```cmd
tutorial
tutorial places and areas
tutorial command blocks
tutorial fill
```

The lessons have pictures of what commands make, and every example has a Try button that puts it in the chat.

### calc

works out a number ($result keeps it) (changes no blocks). Also: `calculate`, `math` or `compute`.

    calc <number>

- the words right after it: a number (number), needed

```cmd
calc 2 + 3 * 4
calc sqrt(2) * 10
calc distance from me to spawn
calc there.y - here.y
```

### seed

the world's seed (changes no blocks).

    seed


```cmd
seed
```

## Commands: Generate

### tree

grows a tree (or a boulder, log, giant mushroom...) as the world grows them: what the land there grows, or the species named (makes blocks). Also: `grow`, `grow tree`, `plant tree` or `plant`.

    tree [<where>] [at <where>] [seed <the same seed grows the same tree>] [oak|birch|pine|jungle|acacia|blossom|palm|cactus|boulder|fallen log|giant mushroom|rock|swamp|snowy|tree|static]

- the words right after it: a place (where), may be left out
- `at` or `on`: a place, where
- `seed`: a number, the same seed grows the same tree
- flag `oak` or `oaks`
- flag `birch` or `birches`
- flag `pine`, `pines`, `spruce`, `fir` or `conifer`
- flag `jungle`, `jungle giant`, `giant tree` or `kapok`
- flag `acacia` or `acacias`
- flag `blossom`, `cherry`, `sakura` or `cherry blossom`
- flag `palm` or `palms`
- flag `cactus` or `cacti`
- flag `boulder` or `boulders`
- flag `fallen log`, `log` or `logs`
- flag `giant mushroom`, `mushroom` or `mushrooms`
- flag `rock` or `rocks`
- flag `swamp` or `swampy`
- flag `snowy` or `frozen`
- flag `tree` or `trees`
- flag `static`, `anchored` or `pinned`

```cmd
tree
grow oak at there
grow jungle giant at 10 40 -20
plant birch here seed 7
grow pine there snowy
grow giant mushroom at there
```

It stands on the ground under the place named (or on top of the ground there). Species: oak, birch, pine, jungle giant, acacia, blossom, palm, cactus, and boulder, fallen log, giant mushroom, rock. Without one it grows what the biome there grows. swamp or snowy grow it as it grows in that land.

### forest

grows a forest over an area: trees spaced as nature spaces them, on soil with room above (makes blocks). Also: `grow forest`, `plant forest`, `woods` or `grove`.

    forest [<area>] [density <how many of the spots grow a tree (default 60%)>] [spacing <how far apart trees grow (blocks)>] [seed <the same seed grows the same forest>] [oak|birch|pine|jungle|acacia|blossom|palm|cactus|boulder|fallen log|giant mushroom|rock|swamp|snowy|tree|force|static]

- the words right after it: an area (area), may be left out
- `density`: a number, how many of the spots grow a tree (default 60%)
- `spacing` or `apart`: a number, how far apart trees grow (blocks)
- `seed`: a number, the same seed grows the same forest
- flag `oak` or `oaks`
- flag `birch` or `birches`
- flag `pine`, `pines`, `spruce`, `fir` or `conifer`
- flag `jungle`, `jungle giant`, `giant tree` or `kapok`
- flag `acacia` or `acacias`
- flag `blossom`, `cherry`, `sakura` or `cherry blossom`
- flag `palm` or `palms`
- flag `cactus` or `cacti`
- flag `boulder` or `boulders`
- flag `fallen log`, `log` or `logs`
- flag `giant mushroom`, `mushroom` or `mushrooms`
- flag `rock` or `rocks`
- flag `swamp` or `swampy`
- flag `snowy` or `frozen`
- flag `tree` or `trees`
- flag `force`
- flag `static`, `anchored` or `pinned`

```cmd
forest selection
forest around me radius 40
forest selection birch pine density 80%
forest around me radius 30 palm spacing 12
forest selection boulders density 30%
```

Every spot grows what its own land grows (a forest that crosses from plains into taiga changes with it) unless species are named; with several, each tree is one of them. Trees grow only on soil (grass, dirt, sand, snow...) with room above: not on roofs, leaves or under water.

### build

builds a house, tower, ruin, well or stilt hut as the world builds them, in the style of the land or the one named (makes blocks). Also: `construct` or `erect`.

    build [<where>] [at <where (its middle)>] [facing <which way its door faces (default: toward you)>] [stories <how many stories>] [size <width by depth>] [seed <the same seed builds the same building>] [house|tower|ruin|well|hut|village|nordic|desert|mountain|jungle|force|static]

- the words right after it: a place (where), may be left out
- `at` or `on`: a place, where (its middle)
- `facing`, `door facing` or `door toward`: a direction, which way its door faces (default: toward you)
- `stories`, `floors` or `levels`: a number, how many stories
- `size`: a size, width by depth
- `seed`: a number, the same seed builds the same building
- flag `house`, `houses`, `cottage` or `home`
- flag `tower`, `towers` or `watchtower`
- flag `ruin`, `ruins` or `ruined house`
- flag `well` or `wells`
- flag `hut`, `huts`, `stilt hut` or `stilt house`
- flag `village`, `plaster` or `timbered`
- flag `nordic`, `cabin`, `log cabin`, `wooden` or `alpine`
- flag `desert` or `adobe`
- flag `mountain`, `castle` or `fortified`
- flag `jungle`, `tropical` or `thatched`
- flag `force`
- flag `static`, `anchored` or `pinned`

```cmd
build house at there
build tower there stories 5
build nordic house here facing south
build ruin at there
build well at there
build desert house there size 20 by 14 seed 3
```

Kinds: house, tower, ruin, well, stilt hut. Styles: village, nordic, desert, mountain, tropical (without one, the style the biome builds in). It sits on the ground there: foundations go down to the lowest ground under it, a hillside is dug into, and a stilt hut stands above the water.

## Rules

`rule <name> on|off` sets one; `rule <name>` says whether it is on; `rules` lists them. They are saved with the world.

- `sand falls` (also `powders fall`, `gravity` or `sand`): sand, gravel and snow fall and pile up (on in a new world)
- `liquids flow` (also `water flows`, `liquids`, `water` or `lava flows`): water, lava and oil flow and level out (on in a new world)
- `gas rises` (also `gases rise`, `gas`, `smoke rises` or `smoke`): smoke and steam rise and drift (on in a new world)
- `fire burns` (also `fire spreads` or `fire`): fire burns what it touches and spreads (on in a new world)
- `explosives` (also `explosions`, `explosives go off` or `tnt`): fire, lava and blasts set explosives off (on in a new world)
- `command blocks` (also `command blocks run` or `blocks run`): command blocks run on their own (every, near, on signal...) (on in a new world)
- `time passes` (also `daylight cycle`, `day cycle` or `time`): the sun and the moon move (time stop does the same) (on in a new world)
- `survival building` (also `survival` or `building survival`): the build tools are limited in reach: 15 voxels away, 32 a side, 1024 blocks and 8 copies at once (off in a new world)

## Textures

What blocks are made of. A name may be written with spaces or `_`, and two-word names either way round (`planks oak` or `oak planks`); plurals work too. A texture alone makes a cube.

- `stone`
- `deepstone` (also `deep stone` or `deepslate`)
- `granite`
- `diorite`
- `andesite`
- `slate`
- `calcite`
- `limestone`
- `sandstone`
- `red sandstone`
- `terracotta`
- `basalt`
- `obsidian`
- `marble`
- `tuff`
- `bedrock`: not in the creative menu
- `ore coal` (also `coal`)
- `ore copper`
- `ore iron`
- `ore gold`
- `ore gem` (also `gem`, `gems`, `diamond` or `diamond ore`): glows
- `ore ruby` (also `ruby` or `rubies`): glows
- `dirt`
- `grass`
- `grass forest`
- `grass dry`
- `grass lush`
- `grass cold`
- `podzol`
- `mud`
- `clay`
- `sand`: falls and piles up
- `red sand`: falls and piles up
- `gravel`: falls and piles up
- `snow`: falls and piles up
- `ice`: see-through
- `packed ice` (also `blue ice`)
- `moss`
- `ash`: falls and piles up
- `peat`
- `bark oak` (also `log`, `bark`, `oak log`, `trunk` or `oak bark`)
- `bark birch` (also `birch log` or `birch bark`)
- `bark pine` (also `pine log`, `spruce log` or `pine bark`)
- `bark jungle` (also `jungle log` or `jungle bark`)
- `bark acacia` (also `acacia log` or `acacia bark`)
- `bark palm` (also `palm log`, `palm bark` or `palm trunk`)
- `planks oak` (also `oak`, `wood`, `planks`, `wooden` or `oak wood`)
- `planks birch` (also `birch` or `birch wood`)
- `planks pine` (also `pine`, `spruce` or `pine wood`)
- `planks dark` (also `dark oak`, `dark wood` or `walnut`)
- `planks red` (also `acacia`, `red wood` or `redwood`)
- `wood rings` (also `log end`, `tree rings` or `cut log`)
- `leaves` (also `oak leaves` or `leaf`): has holes, catches fire
- `leaves birch`: has holes, catches fire
- `leaves pine`: has holes, catches fire
- `leaves jungle`: has holes, catches fire
- `leaves acacia`: has holes, catches fire
- `blossom`: has holes, catches fire
- `palm leaf`: has holes, catches fire
- `vine`: has holes, catches fire
- `plant grass` (also `tall grass` or `grass plant`): has holes, catches fire
- `plant dry`: has holes, catches fire
- `dead bush`: has holes, catches fire
- `reed`: has holes, catches fire
- `cactus`
- `lily`
- `mushroom red`
- `mushroom brown`
- `mushroom stem`
- `leaf litter`: has holes, catches fire
- `flower red`: has holes, catches fire
- `flower yellow`: has holes, catches fire
- `flower blue`: has holes, catches fire
- `flower white`: has holes, catches fire
- `flower purple`: has holes, catches fire
- `flower orange`: has holes, catches fire
- `bricks`
- `stone bricks`
- `sandstone bricks`
- `dark bricks`
- `cobble` (also `cobblestone`)
- `mossy cobble` (also `mossy cobblestone`)
- `tiles white` (also `tiles` or `tile`)
- `tiles dark`
- `tiles terracotta`
- `polished stone` (also `smooth stone`)
- `roof tiles` (also `roof` or `roofing`)
- `plaster`
- `concrete`
- `thatch`: catches fire
- `wool white`: catches fire
- `wool light gray`: catches fire
- `wool gray`: catches fire
- `wool black`: catches fire
- `wool red`: catches fire
- `wool orange`: catches fire
- `wool yellow`: catches fire
- `wool lime`: catches fire
- `wool green`: catches fire
- `wool cyan`: catches fire
- `wool light blue`: catches fire
- `wool blue`: catches fire
- `wool purple`: catches fire
- `wool magenta`: catches fire
- `wool pink`: catches fire
- `wool brown`: catches fire
- `paint white`
- `paint light gray`
- `paint gray`
- `paint black`
- `paint red`
- `paint orange`
- `paint yellow`
- `paint lime`
- `paint green`
- `paint cyan`
- `paint light blue`
- `paint blue`
- `paint purple`
- `paint magenta`
- `paint pink`
- `paint brown`
- `iron` (also `metal`)
- `steel`
- `copper`
- `copper aged`
- `gold`
- `command` (also `cmd` or `command panel`): glows
- `glass`: see-through
- `glass blue`: see-through
- `glass green`: see-through
- `glass red`: see-through
- `glass amber`: see-through
- `lamp warm` (also `lamp`, `light`, `warm light` or `warm lamp`): glows
- `lamp white` (also `white light`): glows
- `lamp blue` (also `blue light`): glows
- `lamp red` (also `red light`): glows
- `lamp green` (also `green light`): glows
- `glowstone` (also `glow stone`): glows
- `crystal`: glows, see-through
- `amethyst`: glows, see-through
- `ember`: glows
- `water`: flows, see-through
- `lava`: flows, glows
- `fire`: burns, glows, has holes
- `smoke`: rises and drifts, see-through
- `steam`: rises and drifts, see-through
- `toxic gas` (also `gas`, `poison gas` or `poison`): rises and drifts, see-through
- `oil`: flows, see-through, catches fire
- `tnt` (also `dynamite`, `explosive` or `explosives`): explodes
- `nuclear` (also `nuke` or `uranium`): explodes
- `char` (also `charcoal`, `charred` or `burnt`)
- `bismuth`
- `titanium`
- `glass iridescent`: see-through

## Models

The shapes blocks take. Without one a block is a cube (`full`).

- `full` (also `cube`, `block` or `full block`)
- `slab` (also `half slab`, `half block` or `half`): of the layer family (thicken and thin step through it), turns upside down on ceilings
- `layer 4`: of the layer family (thicken and thin step through it), turns upside down on ceilings, not in the creative menu
- `layer 12`: of the layer family (thicken and thin step through it), turns upside down on ceilings, not in the creative menu
- `carpet` (also `rug` or `mat`): of the layer family (thicken and thin step through it)
- `panel`: of the layer family (thicken and thin step through it), not in the creative menu
- `layer 2`: of the layer family (thicken and thin step through it), turns upside down on ceilings, not in the creative menu
- `layer 5`: of the layer family (thicken and thin step through it), turns upside down on ceilings, not in the creative menu
- `layer 6`: of the layer family (thicken and thin step through it), turns upside down on ceilings, not in the creative menu
- `layer 7`: of the layer family (thicken and thin step through it), turns upside down on ceilings, not in the creative menu
- `layer 9`: of the layer family (thicken and thin step through it), turns upside down on ceilings, not in the creative menu
- `layer 10`: of the layer family (thicken and thin step through it), turns upside down on ceilings, not in the creative menu
- `layer 11`: of the layer family (thicken and thin step through it), turns upside down on ceilings, not in the creative menu
- `layer 13`: of the layer family (thicken and thin step through it), turns upside down on ceilings, not in the creative menu
- `layer 14`: of the layer family (thicken and thin step through it), turns upside down on ceilings, not in the creative menu
- `layer 15`: of the layer family (thicken and thin step through it), turns upside down on ceilings, not in the creative menu
- `quarter` (also `quarter block`): turns upside down on ceilings
- `eighth` (also `eighth block` or `corner block`): turns upside down on ceilings
- `mini cube` (also `small cube`)
- `tiny cube`
- `plate`
- `wedge` (also `slope` or `ramp`): turns upside down on ceilings
- `wedge outer` (also `outer slope`, `slope corner` or `corner slope`): turns upside down on ceilings
- `wedge half` (also `half slope` or `low slope`): turns upside down on ceilings
- `wedge half top`: turns upside down on ceilings
- `stairs` (also `stair` or `staircase`): turns upside down on ceilings
- `spike`
- `round edge`: turns upside down on ceilings
- `cove`: turns upside down on ceilings
- `round corner`: turns upside down on ceilings
- `pillar 2` (also `rod` or `stick`): of the pillar family (thicken and thin step through it)
- `pillar 4` (also `post`, `pole` or `thin pillar`): of the pillar family (thicken and thin step through it), not in the creative menu
- `pillar 8` (also `pillar` or `thick pillar`): of the pillar family (thicken and thin step through it)
- `pillar 12`: of the pillar family (thicken and thin step through it), not in the creative menu
- `column 4`: of the column family (thicken and thin step through it)
- `column 8`: of the column family (thicken and thin step through it)
- `column 12`: of the column family (thicken and thin step through it), not in the creative menu
- `stub 4`: of the stub family (thicken and thin step through it)
- `stub 8`: of the stub family (thicken and thin step through it)
- `stub 12`: of the stub family (thicken and thin step through it), not in the creative menu
- `beam`
- `cornice`: builds itself: laid along a wall it stays a run; blocks k high and k deep along a run become one k times as big; where two runs meet at a right angle the corner turns round it
- `cornice corner`
- `cornice inner corner`
- `moulding`: builds itself: laid along a wall it stays a run; blocks k high and k deep along a run become one k times as big; where two runs meet at a right angle the corner turns round it
- `moulding corner`
- `moulding inner corner`
- `skirting`: builds itself: laid along a wall it stays a run; blocks k high and k deep along a run become one k times as big; where two runs meet at a right angle the corner turns round it
- `skirting corner`
- `skirting inner corner`
- `wall`: of the pane family (thicken and thin step through it)
- `thin wall` (also `thin wall`): of the pane family (thicken and thin step through it), not in the creative menu
- `pane`: of the pane family (thicken and thin step through it)
- `pane 6`: of the pane family (thicken and thin step through it), not in the creative menu
- `pane 10`: of the pane family (thicken and thin step through it), not in the creative menu
- `pane 12`: of the pane family (thicken and thin step through it), not in the creative menu
- `pane 14`: of the pane family (thicken and thin step through it), not in the creative menu
- `fence`
- `bars`
- `frame`
- `ladder`
- `chain`
- `baluster`
- `corbel`
- `arch`
- `arch pointed`
- `arch segmental`
- `arch quarter`
- `roman arch`: builds itself: laid as an upside-down U in a wall (a top row, a leg down at each end), it becomes one arch of its kind over the opening, more legs an arcade
- `gothic arch`: builds itself: laid as an upside-down U in a wall (a top row, a leg down at each end), it becomes one arch of its kind over the opening, more legs an arcade
- `segmental arch`: builds itself: laid as an upside-down U in a wall (a top row, a leg down at each end), it becomes one arch of its kind over the opening, more legs an arcade
- `arabian arch`: builds itself: laid as an upside-down U in a wall (a top row, a leg down at each end), it becomes one arch of its kind over the opening, more legs an arcade
- `indian arch`: builds itself: laid as an upside-down U in a wall (a top row, a leg down at each end), it becomes one arch of its kind over the opening, more legs an arcade
- `tuscan column`
- `tuscan capital`
- `doric column`
- `doric capital`
- `ionic column`
- `ionic capital`
- `corinthian column`
- `corinthian capital`
- `composite column`
- `composite capital`
- `hollow`
- `sphere` (also `ball` or `orb`)
- `dome`
- `cylinder`: of the column family (thicken and thin step through it)
- `cone`
- `pyramid`
- `barrel`
- `cross` (also `plant` or `x plant`)
- `tuft`
- `flower`
- `reed`
- `sprout`
- `bush`
- `leaf cluster`
- `pebbles`
- `mushroom`
- `crystal`
- `frond`
- `curtain`
- `lily pad` (also `lily pad` or `pad`)
- `stump`
- `twig`
- `rock`
- `table`
- `chair` (also `seat`)
- `lantern`: turns upside down on ceilings
- `button`
- `post lamp` (also `street lamp` or `streetlight`)
- `shelf`
- `crate`: not in the creative menu
- `bed`
- `urn`
- `ball finial`
- `dining chair`
- `dining table`
- `single bed`
- `back panel`: turns upside down on ceilings
- `step`: turns upside down on ceilings
- `rail post`

## Mixes

Two textures in one block: `<texture> and <texture> <mix> [<amount>%] [<parameter> <value>...]`, for example `stone and moss veins 30% scale 2 seed 7`. A bare percentage sets the mix's main amount.

- `noise` (also `blend`, `blended`, `noisy`, `mottled` or `patchy`): `scale`, `amount b`, `softness` or `seed`; a bare % sets amount b
- `veins` (also `vein`, `veined` or `marbled`): `scale`, `width`, `softness` or `seed`; a bare % sets width
- `spots` (also `spotted`, `specks`, `speckled`, `dots` or `dotted`): `size`, `density`, `softness` or `seed`; a bare % sets density
- `stripes` (also `striped`, `bands` or `banded`): `width`, `amount b`, `angle` or `seed`; a bare % sets amount b
- `checker` (also `checkered`, `checkerboard` or `chequered`): `size` or `seed`
- `gradient` (also `gradient v`, `vertical gradient`, `fade` or `faded`): `span`, `offset`, `softness` or `seed`; a bare % sets offset
- `edge` (also `edges`, `edged`, `border`, `bordered` or `rim`): `width`, `roughness` or `seed`; a bare % sets width
- `top` (also `top cover`, `topped`, `capped` or `covered`): `depth`, `roughness`, `side cover` or `seed`; a bare % sets depth
- `dither` (also `dithered`): `amount b` or `seed`; a bare % sets amount b
- `cracks` (also `cracked` or `crackled`): `scale`, `width` or `seed`; a bare % sets width
- `random` (also `randomly` or `scattered`): `amount b` or `seed`; a bare % sets amount b
- `luma` (also `overlay` or `luminance`): `strength`; a bare % sets strength
- `tint` (also `tinted`): `strength`; a bare % sets strength
- `sideways gradient` (also `gradient h`, `horizontal gradient` or `side gradient`): `span`, `offset`, `softness` or `seed`; a bare % sets offset
- `grid` (also `gridded`, `lines` or `lined`): `size`, `line width`, `offset` or `seed`; a bare % sets line width

## Colours

Any texture in any colour: before the texture (`red marble`, `#c03020 planks`, `colour sand stone`) or after it (`marble coloured #c03020`; also `colored`, `painted`, `dyed` or `stained`; a hex colour needs no word: `marble #c03020`), then how it lies on the texture and how much of it: `planks coloured ochre multiply 60%`. Each texture of a mix has its own (`stone and blue moss`, `stone and moss, moss coloured olive`). A colour is a name below, `#rgb` or `#rrggbb`; `no colour` (or `uncoloured`) is none. Texture names come first: `red sand` is the red sand texture, `colour red sand` sand coloured red, and `red sand coloured red` the red sand texture coloured red. `paint <area> with <colour>` colours blocks and keeps their textures; `red marble`, `coloured` and `uncoloured` pick blocks out.

How the colour lies on the texture (`paint` unless another is said):

- `paint`: the block comes out the colour, with its texture's light and dark
- `multiply`: the texture times the colour: darker, as a glaze or a stain
- `screen`: the opposite of multiply: lighter, as coloured light on it
- `add`: the texture plus the colour: lighter, toward white
- `subtract`: the texture less the colour: darker, toward black
- `overlay`: multiply in the texture's darks and screen in its lights: more contrast
- `soft light`: a gentler overlay
- `hard light`: overlay by the colour's light and dark instead of the texture's
- `darken`: the darker of the texture and the colour, in each of red, green and blue
- `lighten`: the lighter of the two, in each of red, green and blue
- `colour`: the colour's hue and saturation at the texture's lightness
- `hue`: the colour's hue at the texture's saturation and lightness
- `saturation`: the texture as saturated as the colour
- `luminosity`: the texture's hue and saturation at the colour's lightness
- `replace`: the colour itself (the texture's relief still shows in its light)

Colour names (`gray` works for every `grey`):

`white` #f4f4f0, `off white` #ece8dc, `snow` #fafafa, `cream` #f2e8c9, `ivory` #f6f0dc, `pearl` #e8e2d4, `bone` #e3dac9, `silver` #c0c0c0, `light grey` #bdbdbd, `grey` #8c8c8c, `ash` #a39e93, `stone grey` #8a867d, `slate` #6a737b, `dark grey` #555555, `smoke` #738276, `charcoal` #36454f, `black` #1c1c1c, `jet black` #0e0e0e, `ebony` #2b2622, `red` #c62828, `bright red` #e8231a, `dark red` #8b1a1a, `light red` #e57373, `crimson` #b0182f, `scarlet` #e0301e, `cherry` #a3192d, `ruby` #9b111e, `garnet` #73161e, `blood red` #7e0a0a, `maroon` #6b1d1d, `burgundy` #800020, `wine` #722f37, `brick red` #a8402b, `brick` #9c4a33, `rust` #a5481e, `tomato` #e5533c, `raspberry` #b3244e, `strawberry` #d33f4a, `cardinal` #c41e3a, `oxblood` #4a0f12, `pink` #f0a6b5, `light pink` #f7c6cf, `hot pink` #e0457b, `rose` #d9607a, `dusty rose` #c08081, `blush` #de9e9e, `salmon` #f08c73, `coral` #f07f5e, `peach` #f5bc96, `apricot` #f3b07a, `flesh` #e8b796, `orange` #e8781e, `dark orange` #c45a12, `light orange` #f4a96a, `tangerine` #f28500, `pumpkin` #d9661f, `carrot` #ed7a1c, `amber` #f0a020, `copper` #b4643c, `ginger` #b0652b, `flame` #e25822, `cinnamon` #9c5b2e, `ochre` #cc7722, `yellow` #f2c91c, `bright yellow` #ffe11a, `light yellow` #f8e88b, `lemon` #f2e33a, `canary` #f5e04f, `butter` #f2df8c, `vanilla` #f1e3b3, `gold` #d4a62a, `golden` #d9a521, `honey` #d79c2c, `mustard` #c99a19, `straw` #dcc77a, `wheat` #e0c991, `sand` #d8c08a, `champagne` #ecd9b0, `brass` #b5a642, `khaki` #bdb07a, `buff` #dbb682, `brown` #7b4a26, `dark brown` #4a2d18, `light brown` #a8784a, `chocolate` #5c3317, `coffee` #6f4e37, `mocha` #805e4a, `cocoa` #6b4632, `caramel` #b97a3a, `chestnut` #8b4a2f, `mahogany` #6c2d1e, `walnut` #5d4330, `oak` #a07a4a, `pine` #c9a26b, `cedar` #9c5a3c, `rosewood` #65000b, `tan` #c8a27a, `beige` #e0d2b4, `taupe` #8b7f70, `fawn` #c9a074, `clay` #b06a47, `mud` #6b5640, `bronze` #9c6b30, `green` #3c8c3c, `bright green` #3cc83c, `dark green` #1f4d23, `light green` #93c98b, `forest green` #2a5d34, `grass green` #5a9c3a, `leaf green` #4d8c2f, `moss green` #6b7d3a, `olive` #7a7a2e, `olive green` #5d6b2f, `sage` #9caa82, `mint` #9fdcbc, `lime` #9acd32, `chartreuse` #b2d22a, `pistachio` #a8c77f, `avocado` #5f7a29, `pea green` #8eab45, `bottle green` #0b4a32, `hunter green` #355e3b, `pine green` #1f5c46, `fern` #58884a, `spring green` #4ec27a, `emerald` #2e9a5f, `jade` #2f9a74, `sea green` #3b8a6a, `seafoam` #8fd1b6, `teal` #227a7a, `turquoise` #3cb4b0, `aqua` #5ac8d0, `aquamarine` #76d0b8, `cyan` #28b4c8, `blue` #2c55b0, `bright blue` #1f6fe0, `dark blue` #1b2c6b, `light blue` #9cc4e8, `sky blue` #7fb8e6, `baby blue` #b4d5f0, `powder blue` #b6d0e2, `ice blue` #cfe6f2, `azure` #3b8fd4, `royal blue` #2a4fbf, `navy` #1a2550, `midnight blue` #191d45, `ocean blue` #245d8f, `steel blue` #4a78a4, `slate blue` #5a6a9a, `denim` #3a5f8e, `cornflower blue` #6a8fda, `periwinkle` #a3aee6, `sapphire` #1e3f8f, `purple` #6a2c8c, `dark purple` #3d1a52, `light purple` #b39ad2, `violet` #7a4cc2, `lavender` #b8a6dc, `lilac` #c4a3d4, `mauve` #b07ca8, `plum` #7a3a6a, `magenta` #c42c8c, `fuchsia` #d23fa0, `orchid` #c36fc0, `amethyst` #8a5ec2, `grape` #5c2a6b, `eggplant` #4b2840, `aubergine` #3b1f33, `mulberry` #7c2b52

Historical pigments (the picker's row of them):

`lead white` #efebe0, `chalk` #f2efe6, `lime white` #ebe6d8, `lamp black` #1e1d1c, `bone black` #272320, `vermilion` #d6402a, `cinnabar` #c8432d, `red lead` #e05c2a, `red ochre` #9e4532, `madder` #b8343c, `carmine` #960c22, `tyrian purple` #661a45, `han purple` #4f3a8e, `yellow ochre` #c99a3c, `orpiment` #e6b23a, `realgar` #d0603a, `saffron` #e9b03a, `gamboge` #e09a1c, `naples yellow` #f0cf6a, `lead tin yellow` #e6cf5a, `imperial yellow` #f2b61c, `raw sienna` #c27a40, `burnt sienna` #a5502f, `raw umber` #7a6040, `burnt umber` #6b3a22, `sepia` #6b4524, `terracotta` #c2603e, `green earth` #7a8a5c, `malachite` #2e8a54, `verdigris` #3f9e8c, `celadon` #9cc8a8, `egyptian blue` #1f4fa0, `han blue` #4a69b8, `azurite` #2f5a9e, `ultramarine` #26389a, `lapis lazuli` #26619c, `smalt` #2a4a9a, `indigo` #2b3a68, `maya blue` #6fb8d8, `gold leaf` #d4a73a

<!-- REFERENCE ENDS -->
