-- Trivox base content. This file is an ordinary mod: copy it as a template for your own.
-- Units: models are 16x16x16 per voxel (one voxel = 1/3 m). Textures are procedural patterns
-- evaluated from 3D world coordinates, so they never repeat.
game.require("textures")
game.require("models")

-- reactions: when texture A touches texture B, A becomes RA and B becomes RB (nil = unchanged)
game.reaction("lava", "water", "basalt", "steam")
game.reaction("water", "lava", "steam", "basalt")
game.reaction("fire", "water", "steam", nil)
game.reaction("water", "fire", nil, "steam")
game.reaction("lava", "ice", "basalt", "water")
game.reaction("fire", "snow", "steam", "water")
game.reaction("fire", "ice", "steam", "water")
