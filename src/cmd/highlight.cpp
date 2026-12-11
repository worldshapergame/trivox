// How command text looks: see highlight.h.
#include "cmd/highlight.h"
#include <algorithm>
#include <cmath>
#include "world/registry.h"

namespace cmd {

namespace {
constexpr Color kVerb(255, 200, 64), kKeyword(172, 178, 190), kFlag(236, 218, 150), kModel(96, 224, 240),
    kMix(226, 164, 226), kNumber(160, 240, 144), kUnit(118, 200, 108), kPlace(186, 148, 255), kDirection(206, 170, 255),
    kPlayer(255, 146, 202), kVariable(218, 200, 255), kLogic(255, 162, 66), kString(218, 186, 138),
    kComment(122, 130, 114), kOperator(212, 212, 212), kFiller(132, 132, 132), kProperty(146, 202, 255),
    kFunction(128, 226, 194), kError(255, 98, 98), kText(226, 229, 234);
// second meanings (outlines): deep colours, so the light letters inside them stay readable (a light outline around
// light letters fills the gaps between them)
constexpr Color kOReads(24, 64, 170), kOCreates(10, 96, 34), kODestroys(176, 20, 20), kOMatched(140, 74, 0),
    kOPerson(120, 30, 104), kOPosition(190, 60, 10);
constexpr Color kAxis[3] = {Color(200, 44, 44), Color(40, 164, 62), Color(52, 94, 214)};
constexpr Color kBrace[6] = {Color(255, 214, 0), Color(222, 116, 218), Color(92, 182, 255),
                             Color(122, 222, 122), Color(255, 152, 82), Color(182, 142, 255)};
constexpr Color kArea[6] = {Color(255, 208, 64), Color(64, 192, 255), Color(255, 112, 160),
                            Color(128, 240, 128), Color(200, 140, 255), Color(255, 150, 60)};
constexpr Color kLineError(255, 70, 70), kLineAssumed(240, 212, 84), kLineDestroys(232, 60, 60);

Color outlineOf(uint8_t o) {
  switch (o) {
    case O_READS: return kOReads;
    case O_CREATES: return kOCreates;
    case O_DESTROYS: return kODestroys;
    case O_MADE: return kOCreates;
    case O_MATCHED: return kOMatched;
    case O_PERSON: return kOPerson;
    case O_POSITION: return kOPosition;
    default: return Color(0, 0, 0, 0);
  }
}
}  // namespace

TextStyle textBase() {
  TextStyle t;
  t.fill = kText;
  t.shadow = true;
  return t;
}

// light enough to read on the dark chat glass: dark colours are lifted towards white (keeping their hue)
static Color readable(float (&c)[3]) {
  float l = 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2];
  const float minL = 0.6f;
  if (l < minL) {
    float t = (minL - l) / std::max(1e-3f, 1.0f - l);
    for (float& v : c) v = v + (1.0f - v) * t;
  }
  return Color((uint8_t)std::lround(c[0] * 255), (uint8_t)std::lround(c[1] * 255), (uint8_t)std::lround(c[2] * 255));
}

Color texColor(const Registry& reg, int tex) {
  if (tex < 0 || tex >= reg.textureCount()) return Color(200, 200, 200);
  vec3 a = reg.tex(tex).albedo;
  float c[3];
  for (int k = 0; k < 3; k++) c[k] = std::pow(std::clamp(a[k], 0.0f, 1.0f), 1.0f / 2.2f);
  return readable(c);
}

Color colourWordColor(uint32_t rgb) {
  float c[3] = {((rgb >> 16) & 255) / 255.0f, ((rgb >> 8) & 255) / 255.0f, (rgb & 255) / 255.0f};
  return readable(c);
}

Color areaColor(int n) { return kArea[(n < 0 ? 0 : n) % 6]; }

TextStyle styleOf(const Span& s, const Registry& reg) {
  TextStyle t = textBase();
  switch (s.cat) {
    case Cat::Verb: t.fill = kVerb; break;
    case Cat::Keyword: t.fill = kKeyword; break;
    case Cat::Flag: t.fill = kFlag; break;
    case Cat::Texture: t.fill = texColor(reg, s.id); break;
    case Cat::Model: t.fill = kModel; break;
    case Cat::Mix:
      if (s.id >= 0 && s.id2 >= 0) {
        t.fill = texColor(reg, s.id);
        t.fill2 = texColor(reg, s.id2);
      } else t.fill = kMix;
      break;
    case Cat::Number: t.fill = kNumber; break;
    case Cat::Unit: t.fill = kUnit; break;
    case Cat::Place: t.fill = kPlace; break;
    case Cat::Direction: t.fill = kDirection; break;
    case Cat::Player: t.fill = kPlayer; break;
    case Cat::Variable:
    case Cat::Definition: t.fill = kVariable; break;
    case Cat::Logic: t.fill = kLogic; break;
    case Cat::Brace: t.fill = kBrace[(s.depth < 0 ? 0 : s.depth) % 6]; break;
    case Cat::String: t.fill = kString; break;
    case Cat::Comment: t.fill = kComment; break;
    case Cat::Operator: t.fill = kOperator; break;
    case Cat::Filler: t.fill = kFiller; break;
    case Cat::Property: t.fill = kProperty; break;
    case Cat::Function: t.fill = kFunction; break;
    case Cat::Error: t.fill = kError; break;
    case Cat::Colour:  // (in the colour, made readable, over a line of the colour itself)
      t.fill = colourWordColor((uint32_t)std::max(0, s.id));
      t.underKind = LINE_SOLID;
      t.under = Color::hex((uint32_t)std::max(0, s.id));
      break;
    default: break;
  }
  t.outline = outlineOf(s.outline);
  if (s.cat == Cat::Number && s.axis >= 1 && s.axis <= 3) t.outline = kAxis[s.axis - 1];
  if (t.outline.a) t.shadow = false;
  // one underline: what is wrong first, then what was assumed, then what it destroys, then a glow
  if (s.deco & D_ERROR) {
    t.underKind = LINE_WAVY;
    t.under = kLineError;
  } else if (s.deco & D_ASSUMED) {
    t.underKind = LINE_DOTTED;
    t.under = kLineAssumed;
  } else if (s.deco & D_DESTROYS) {
    t.underKind = LINE_DOUBLE;
    t.under = kLineDestroys;
  } else if (s.deco & D_GLOW) {
    t.underKind = LINE_SOLID;
    t.under = (s.cat == Cat::Texture ? texColor(reg, s.id) : t.fill).alpha(170);
  }
  if (s.deco & D_AREA) {
    t.overKind = LINE_SOLID;
    t.over = areaColor(s.area);
  }
  return t;
}

void quietErrors(std::vector<TextRun>& runs, int from, int to) {
  if (to <= from) return;
  for (TextRun& r : runs) {
    if (r.start >= to || r.start + r.len <= from || r.style.underKind != LINE_WAVY) continue;
    r.style.underKind = LINE_NONE;
    if (r.style.fill == kError) {
      r.style.fill = kText;
      r.style.fill2 = Color(0, 0, 0, 0);
    }
  }
}

void highlight(const Script& sc, const Registry& reg, std::vector<TextRun>& out, int offset) {
  out.clear();
  out.reserve(sc.spans.size() * 2);
  for (const Span& s : sc.spans) {
    if (s.len <= 0) continue;
    TextRun r;
    r.start = s.pos + offset;
    r.len = s.len;
    r.style = styleOf(s, reg);
    out.push_back(r);
  }
  // an area's overline runs on across the spaces between its words
  std::vector<const Span*> by;
  for (const Span& s : sc.spans)
    if (s.len > 0) by.push_back(&s);
  std::stable_sort(by.begin(), by.end(), [](const Span* a, const Span* b) { return a->pos < b->pos; });
  for (size_t k = 0; k + 1 < by.size(); k++) {
    const Span& a = *by[k];
    const Span& b = *by[k + 1];
    if (a.area < 0 || a.area != b.area || b.pos <= a.pos + a.len) continue;
    TextRun r;
    r.start = a.pos + a.len + offset;
    r.len = b.pos - (a.pos + a.len);
    r.style = textBase();
    r.style.overKind = LINE_SOLID;
    r.style.over = areaColor(a.area);
    out.insert(out.begin(), r);  // first: the words' own runs win where they overlap
  }
}

}  // namespace cmd
