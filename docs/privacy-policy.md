# Trivox privacy policy

*Draft, to be published at the address given in the Play Store listing. Replace SUPPORT_ADDRESS with the support
email before publishing.*

Trivox is a building game. It has no accounts, no ads, no analytics and no tracking, and it does not collect,
sell or share personal data.

## What stays on your device

Your worlds, settings, mods and the name you choose for yourself are stored only on your device. Uninstalling
Trivox deletes them, unless you have copied them somewhere yourself.

## Playing together

When you play with friends, your device connects directly to theirs. To find each other, the devices exchange a few
short notes through public servers:

- **Relays** that pass the notes on: relay.damus.io, nos.lol, relay.primal.net, nostr.mom, relay.nostr.net,
  offchain.pub, broker.hivemq.com, broker.emqx.io and test.mosquitto.org. The notes are sealed with a key made from
  the room code, so the relays cannot read them. They are sent as notes the relays pass on without storing.
- **Address servers (STUN)** that tell a device the internet address the outside world sees for it:
  stun.l.google.com, stun1.l.google.com, stun.cloudflare.com, global.stun.twilio.com and stun.nextcloud.com.

Once connected, everything the players' devices send each other (chat, the world, edits, positions) is encrypted
with ChaCha20-Poly1305, under keys made from the room code, so only the devices in the game can read it.

As with any game where devices connect directly, these servers and the other players in your game see your
device's internet (IP) address. Trivox's makers run none of these servers and receive nothing from them. Each is run
by its own operator under its own policy.

If your router allows it, Trivox may ask it to forward a port (UPnP or NAT-PMP) while you play together. This
happens only inside your own network.

The **Check connection** button contacts the same relays and address servers to test your connection.

## Updates

The copies of Trivox downloaded from GitHub (not the one from Google Play, which Google Play updates) check
github.com for a new version when they start and every few hours, and download it from there. GitHub sees your
device's internet (IP) address, as with any download, and the version it asks about. You can turn this off under
Settings > Other > Automatic updates. A GitHub token you paste there (needed while the game's repository is
private) is kept only on your device, sealed to your Windows account on Windows and in storage only Trivox can
read elsewhere, and is sent only to GitHub; Remove token deletes it.

## Chat, blocking and reports

Chat messages go only to the players in your game, encrypted on the way. They are not stored anywhere else.
Everyone agrees to the [Play together rules](play-rules.md) before playing with others.

You can mute or block a player, and a host can remove a player, from **Play together > Players**. Blocked names are
stored on your device.

**Report** opens your email app with a message to SUPPORT_ADDRESS. The message contains the player's name, the time,
your game version and the player's last few chat lines, and you add what happened. Nothing is sent until you send
the email yourself. Reports are used only to deal with the problem reported.

## Mods

Mods are made by players, not by Trivox's makers. A mod you add, or one a host's game uses (downloaded for that
visit and deleted when you leave), runs inside the game. Join only people you trust.

## Children

Trivox is not directed at children under 13 and does not knowingly collect personal data from anyone.

## Changes and contact

If this policy changes, the new version will be published at the same address with its date.

Questions: SUPPORT_ADDRESS
