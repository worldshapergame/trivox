# Trivox on Google Play: listing and forms

*Working notes for Play Console. Nothing here is published by the game itself. Replace SUPPORT_ADDRESS and
PRIVACY_URL before pasting. Check each form against the live Play Console: its questions change from time to time.*

## App details

- **App name:** Trivox
- **Developer name (publisher):** Brainiac
- **Package:** today `io.github.worldshapergame.trivox`. Decide before the first upload, because it can never change
  afterwards: to match the publisher it would become `com.brainiac.trivox` (CI test builds then `com.brainiac.trivox.dev`).
  A new id installs as a separate app, so worlds on a phone that has the old build must be moved across first.
- **Category:** Game > Simulation
- **Tags:** Sandbox, Building, Creative, Multiplayer, Physics
- **Contact email:** SUPPORT_ADDRESS
- **Privacy policy:** PRIVACY_URL (from [privacy-policy.md](privacy-policy.md))
- **Terms (Play together rules):** from [play-rules.md](play-rules.md), published next to the privacy policy
- **Price:** set before the first release. Play lets a paid app become free, but never a free app become paid.
- **Ads:** none. **In-app purchases:** none.

## Short description (80 characters at most)

A voxel sandbox with real light and physics. Build alone or with friends.

## Full description (4000 characters at most)

Trivox is a building game made of small blocks, a third of a metre each, so a person is six blocks tall and every
build can be detailed.

BUILD WITH ANY SHAPE
- Around 60 shapes: slabs, stairs, slopes, pillars, arches, furniture, plants and more.
- Any texture on any shape, and two textures mixed with veins, spots, stripes or overlays.
- Any colour on any texture, picked on a colour wheel, with 16 ways to lay it on: multiply, screen, overlay and more.
- Up to four shapes in one cell, and blocks turned to any angle, mirrored, scaled and moved with the rotation pad.

A WORLD THAT BEHAVES
- Anything cut loose falls as one piece. Push it, stack it, pick it up and turn it.
- Sand and gravel pile up, water finds its level, lava flows, fire spreads, smoke rises.
- TNT and nuclear charges blow real craters: stone shelters more than dirt, chains ripple outward.

LIGHT
- Sunlight, shadows, coloured light from glowing blocks, and dark nights lit by the moon's phases.
- View distance without limit: mountains on the horizon are really there.

A WORLD OF YOUR OWN
- The world creator shapes everything: sea level, flatness, land, biomes, rivers, caves, forests and flowers, with
  live previews.
- Trees with real branches and roots, buildings with foundations, giant mushrooms, boulders.

PLAY TOGETHER
- Share an 8-letter room code and friends join from phones and computers alike.
- No accounts and no servers to pay for: devices connect directly, and everything they send each other is
  encrypted.
- Mute, block, report, and remove players from your game.

MAKE IT YOURS
- Commands and command blocks for big builds, rules and generators.
- Lua mods, shared automatically with friends who join your game.

No ads, no in-app purchases, no tracking.

## Graphics

- **Icon:** `res/icon.png` (512 x 512, 32-bit PNG).
- **Feature graphic:** 1024 x 500, made from an in-game view (see below).
- **Phone screenshots:** 2 to 8, 16:9, taken from the game at 1920 x 1080 (see below).

Screenshots and the feature graphic are made from the game with its test commands and kept out of the repository.

**What the screenshots show.** Every shot shows something built or happening, not just terrain:
- a finished build (a house, a tower, a bridge), ideally made with the shape and copy commands;
- players building together, with chat and name tags visible;
- an explosion or falling sand and water in motion;
- night lighting from placed lamps;
- later, NPCs and other features as they land.

At most one shot is landscape only. The current set waits until there are builds and NPCs worth showing; the game is
not being published yet.

## Data safety

Recommended answers, and why:

- **Does your app collect or share any of the required user data types?** No.
  - Trivox has no accounts, analytics, ads or crash reporting, and its makers run no servers.
  - Worlds, settings, the player's name, blocked names and mods stay on the device.
  - Play together connects devices directly. Chat, world data, edits, positions and the player's name are encrypted
    end to end with keys made from the room code (ChaCha20-Poly1305). Only the players' devices can read them; the
    relays and the makers can't. Play's guidance exempts data that only the sender and recipient can read.
  - The signalling notes that pass through public relays are sealed with the room key too.
  - **Report** hands a draft email to the user's own email app; nothing is sent unless the user sends it.
  - **IP addresses:** the other players and the STUN servers and relays see the device's IP address, as with any
    peer-to-peer connection. Trivox doesn't send it anywhere itself, and nothing derives a location from it. The
    privacy policy says so plainly.
- **Is all of the user data collected by your app encrypted in transit?** (Only asked if you answer Yes above.) Yes.
- **Do you provide a way for users to request that their data be deleted?** (Only asked if you answer Yes above.)
  Everything is on the device; uninstalling deletes it.

## Content rating (IARC questionnaire)

- **Category:** Game.
- **Violence:** No. Explosives break blocks; there is no health, damage, blood or harm to characters. (If the
  questionnaire asks about destruction of objects specifically, answer that it is fantasy destruction of blocks.)
- **Sexuality, language, controlled substances, crude humour, gambling:** No.
- **Users can interact or exchange content:** Yes (text chat with players who have the room code, and shared
  builds and mods).
- **Shares user location:** No. **Digital purchases:** No. **Unrestricted internet access:** No.
- **Expected outcome:** a low age rating with the "Users Interact" notice.

## Target audience and content

- **Target age groups:** 13-15, 16-17, 18 and over. Not under 13, and not in the Designed for Families programme:
  chat with other players is open text, moderated only by mute, block, report and the host.
- **Appeals to children?** No (no child-directed art, characters or themes).
- **News app:** No. **Government app:** No. **Financial features:** none. **Health:** No.
- **Ads declaration:** No ads.
- **App access:** everything is available without logging in.

## Play policies checked

- **User-generated content:** players agree to the Play together rules (terms of use, separate from the privacy
  policy) before they can join or host. The game has in-app mute, block (also keeps blocked players out of your
  games), report (email to SUPPORT_ADDRESS with the player's last chat lines) and remove (host). Reports must be
  read and acted on promptly.
- **Downloaded code:** mods are Lua run by Trivox's own interpreter with Trivox's API only (no Android APIs, files
  or network), which Play allows for interpreted code. Mods a host's game uses are downloaded for the visit and
  deleted after; the visitor agrees first. A mod must not be able to break Play policy through that API.
- **Target API level:** 36. **16 KB pages:** checked in CI (`tools/check_16k.py`).
- **Orientation on large screens:** `android:appCategory="game"`, so Android 16 keeps the game in landscape.
- **Permissions:** `INTERNET`, `ACCESS_NETWORK_STATE` and `VIBRATE` only. No location, contacts, camera,
  microphone or storage permissions.

## Release checklist

1. Play developer account, identity check, payments profile (paid app).
2. Upload key: CI signs the bundle on `v*` tags with the key in the `TRIVOX_KEYSTORE_B64` secret (and its
   passwords); Play App Signing keeps the app signing key.
3. `vars.TRIVOX_SUPPORT_EMAIL` set in the repository, so reports reach SUPPORT_ADDRESS.
4. Privacy policy and rules published, and their addresses entered above.
5. Closed test with at least 12 testers opted in for 14 days in a row (new personal accounts), then apply for
   production.
6. Price and countries.
