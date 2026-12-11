#pragma once
// How command text looks wherever it appears (the chat input, commands echoed in the chat, command blocks, help and
// the tutorials): every word is coloured by what it is, and its outline and lines add a second meaning.
//
//   verb            gold; outline red if it destroys or replaces blocks, green if it makes them, blue if it only
//                   reads; a double red underline when it deletes
//   texture         the texture's own colour; outline green where it is what gets made, amber where it is what is
//                   matched; a glowing texture is underlined in its glow
//   model           cyan; outlined like textures
//   mix words       fade from texture A's colour to texture B's
//   number          light green; a coordinate is outlined red (x), green (y) or blue (z)
//   place words     violet (here, there, under, north...)
//   players         pink; outlined plum where the person is meant, red-orange where their position is
//   variables       lavender (definitions too)
//   keywords        grey (from, to, with...)
//   logic           orange (if, repeat, every, wait...)
//   braces          one colour per depth
//   strings         tan; comments dim grey
//   area phrase     an overline in the area's colour (its outline in the world has the same colour)
//   error           a red wavy underline; an assumption (no model: a cube) a yellow dotted one
#include <vector>
#include "cmd/ast.h"
#include "gfx/draw2d.h"

class Registry;

namespace cmd {

TextStyle textBase();                           // what command text looks like where no word was recognised
Color texColor(const Registry& reg, int tex);   // a texture's colour as text (light enough to read on dark glass)
Color colourWordColor(uint32_t rgb);             // a colour's own, as text (the same)
Color areaColor(int n);                         // the n-th area of a line (overline here, outline in the world)
TextStyle styleOf(const Span& s, const Registry& reg);
// the runs for drawing sc.src (offset: where sc.src starts in the drawn text)
void highlight(const Script& sc, const Registry& reg, std::vector<TextRun>& out, int offset = 0);
// the word being typed (bytes from..to) is not wrong yet: no red and no wavy line in it until it is finished
void quietErrors(std::vector<TextRun>& runs, int from, int to);

}  // namespace cmd
