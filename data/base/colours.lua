-- Colour names: what commands, the colour picker and `inspect` call colours. game.colours{ {name, "#rrggbb"}, ... }
-- adds names (a later one of the same name wins); game.colours({...}, {pigment = true}) adds historical pigments,
-- which the picker shows in a row of their own, in this order. Names may have spaces ("light blue"); a texture of
-- the same name wins in commands ("red sand" stays the red sand texture), "colour red" or "#c03020" never do.
-- Values are the colour as it looks on a matte surface in daylight (sRGB, as the picker and the textures have it).

game.colours{
  -- whites, greys and blacks
  {"white", "#f4f4f0"}, {"off white", "#ece8dc"}, {"snow", "#fafafa"}, {"cream", "#f2e8c9"}, {"ivory", "#f6f0dc"},
  {"pearl", "#e8e2d4"}, {"bone", "#e3dac9"}, {"silver", "#c0c0c0"}, {"light grey", "#bdbdbd"}, {"grey", "#8c8c8c"},
  {"ash", "#a39e93"}, {"stone grey", "#8a867d"}, {"slate", "#6a737b"}, {"dark grey", "#555555"}, {"smoke", "#738276"},
  {"charcoal", "#36454f"}, {"black", "#1c1c1c"}, {"jet black", "#0e0e0e"}, {"ebony", "#2b2622"},
  -- reds
  {"red", "#c62828"}, {"bright red", "#e8231a"}, {"dark red", "#8b1a1a"}, {"light red", "#e57373"},
  {"crimson", "#b0182f"}, {"scarlet", "#e0301e"}, {"cherry", "#a3192d"}, {"ruby", "#9b111e"}, {"garnet", "#73161e"},
  {"blood red", "#7e0a0a"}, {"maroon", "#6b1d1d"}, {"burgundy", "#800020"}, {"wine", "#722f37"},
  {"brick red", "#a8402b"}, {"brick", "#9c4a33"}, {"rust", "#a5481e"}, {"tomato", "#e5533c"},
  {"raspberry", "#b3244e"}, {"strawberry", "#d33f4a"}, {"cardinal", "#c41e3a"}, {"oxblood", "#4a0f12"},
  -- pinks
  {"pink", "#f0a6b5"}, {"light pink", "#f7c6cf"}, {"hot pink", "#e0457b"}, {"rose", "#d9607a"},
  {"dusty rose", "#c08081"}, {"blush", "#de9e9e"}, {"salmon", "#f08c73"}, {"coral", "#f07f5e"},
  {"peach", "#f5bc96"}, {"apricot", "#f3b07a"}, {"flesh", "#e8b796"},
  -- oranges
  {"orange", "#e8781e"}, {"dark orange", "#c45a12"}, {"light orange", "#f4a96a"}, {"tangerine", "#f28500"},
  {"pumpkin", "#d9661f"}, {"carrot", "#ed7a1c"}, {"amber", "#f0a020"}, {"copper", "#b4643c"}, {"ginger", "#b0652b"},
  {"flame", "#e25822"}, {"cinnamon", "#9c5b2e"}, {"ochre", "#cc7722"},
  -- yellows
  {"yellow", "#f2c91c"}, {"bright yellow", "#ffe11a"}, {"light yellow", "#f8e88b"}, {"lemon", "#f2e33a"},
  {"canary", "#f5e04f"}, {"butter", "#f2df8c"}, {"vanilla", "#f1e3b3"}, {"gold", "#d4a62a"}, {"golden", "#d9a521"},
  {"honey", "#d79c2c"}, {"mustard", "#c99a19"}, {"straw", "#dcc77a"}, {"wheat", "#e0c991"}, {"sand", "#d8c08a"},
  {"champagne", "#ecd9b0"}, {"brass", "#b5a642"}, {"khaki", "#bdb07a"}, {"buff", "#dbb682"},
  -- browns
  {"brown", "#7b4a26"}, {"dark brown", "#4a2d18"}, {"light brown", "#a8784a"}, {"chocolate", "#5c3317"},
  {"coffee", "#6f4e37"}, {"mocha", "#805e4a"}, {"cocoa", "#6b4632"}, {"caramel", "#b97a3a"}, {"chestnut", "#8b4a2f"},
  {"mahogany", "#6c2d1e"}, {"walnut", "#5d4330"}, {"oak", "#a07a4a"}, {"pine", "#c9a26b"}, {"cedar", "#9c5a3c"},
  {"rosewood", "#65000b"}, {"tan", "#c8a27a"}, {"beige", "#e0d2b4"}, {"taupe", "#8b7f70"}, {"fawn", "#c9a074"},
  {"clay", "#b06a47"}, {"mud", "#6b5640"}, {"bronze", "#9c6b30"},
  -- greens
  {"green", "#3c8c3c"}, {"bright green", "#3cc83c"}, {"dark green", "#1f4d23"}, {"light green", "#93c98b"},
  {"forest green", "#2a5d34"}, {"grass green", "#5a9c3a"}, {"leaf green", "#4d8c2f"}, {"moss green", "#6b7d3a"},
  {"olive", "#7a7a2e"}, {"olive green", "#5d6b2f"}, {"sage", "#9caa82"}, {"mint", "#9fdcbc"},
  {"lime", "#9acd32"}, {"chartreuse", "#b2d22a"}, {"pistachio", "#a8c77f"}, {"avocado", "#5f7a29"},
  {"pea green", "#8eab45"}, {"bottle green", "#0b4a32"}, {"hunter green", "#355e3b"}, {"pine green", "#1f5c46"},
  {"fern", "#58884a"}, {"spring green", "#4ec27a"}, {"emerald", "#2e9a5f"}, {"jade", "#2f9a74"},
  {"sea green", "#3b8a6a"}, {"seafoam", "#8fd1b6"},
  -- blues and blue greens
  {"teal", "#227a7a"}, {"turquoise", "#3cb4b0"}, {"aqua", "#5ac8d0"}, {"aquamarine", "#76d0b8"}, {"cyan", "#28b4c8"},
  {"blue", "#2c55b0"}, {"bright blue", "#1f6fe0"}, {"dark blue", "#1b2c6b"}, {"light blue", "#9cc4e8"},
  {"sky blue", "#7fb8e6"}, {"baby blue", "#b4d5f0"}, {"powder blue", "#b6d0e2"}, {"ice blue", "#cfe6f2"},
  {"azure", "#3b8fd4"}, {"royal blue", "#2a4fbf"}, {"navy", "#1a2550"}, {"midnight blue", "#191d45"},
  {"ocean blue", "#245d8f"}, {"steel blue", "#4a78a4"}, {"slate blue", "#5a6a9a"}, {"denim", "#3a5f8e"},
  {"cornflower blue", "#6a8fda"}, {"periwinkle", "#a3aee6"}, {"sapphire", "#1e3f8f"},
  -- purples
  {"purple", "#6a2c8c"}, {"dark purple", "#3d1a52"}, {"light purple", "#b39ad2"}, {"violet", "#7a4cc2"},
  {"lavender", "#b8a6dc"}, {"lilac", "#c4a3d4"}, {"mauve", "#b07ca8"}, {"plum", "#7a3a6a"}, {"magenta", "#c42c8c"},
  {"fuchsia", "#d23fa0"}, {"orchid", "#c36fc0"}, {"amethyst", "#8a5ec2"}, {"grape", "#5c2a6b"},
  {"eggplant", "#4b2840"}, {"aubergine", "#3b1f33"}, {"mulberry", "#7c2b52"},
}

-- Historical pigments: what painted walls, columns, roofs and statues were coloured with, from the ancient world on
game.colours({
  {"lead white", "#efebe0"}, {"chalk", "#f2efe6"}, {"lime white", "#ebe6d8"}, {"lamp black", "#1e1d1c"},
  {"bone black", "#272320"}, {"vermilion", "#d6402a"}, {"cinnabar", "#c8432d"}, {"red lead", "#e05c2a"},
  {"red ochre", "#9e4532"}, {"madder", "#b8343c"}, {"carmine", "#960c22"}, {"tyrian purple", "#661a45"},
  {"han purple", "#4f3a8e"}, {"yellow ochre", "#c99a3c"}, {"orpiment", "#e6b23a"}, {"realgar", "#d0603a"},
  {"saffron", "#e9b03a"}, {"gamboge", "#e09a1c"}, {"naples yellow", "#f0cf6a"}, {"lead tin yellow", "#e6cf5a"},
  {"imperial yellow", "#f2b61c"}, {"raw sienna", "#c27a40"}, {"burnt sienna", "#a5502f"}, {"raw umber", "#7a6040"},
  {"burnt umber", "#6b3a22"}, {"sepia", "#6b4524"}, {"terracotta", "#c2603e"}, {"green earth", "#7a8a5c"},
  {"malachite", "#2e8a54"}, {"verdigris", "#3f9e8c"}, {"celadon", "#9cc8a8"}, {"egyptian blue", "#1f4fa0"},
  {"han blue", "#4a69b8"}, {"azurite", "#2f5a9e"}, {"ultramarine", "#26389a"}, {"lapis lazuli", "#26619c"},
  {"smalt", "#2a4a9a"}, {"indigo", "#2b3a68"}, {"maya blue", "#6fb8d8"}, {"gold leaf", "#d4a73a"},
}, {pigment = true})
