OSF Identity - Optional Example Pack
====================================

This optional pack is a working, base-game-only example for verifying your
OSF Identity installation and for use as a template when making your own pack.

Requirements
------------
- OSF Identity main framework installed and enabled
- Starfield Steam Edition 1.16.244.0 launched through SFSE
- No third-party hair, skin, or appearance mods required

What this pack changes
----------------------
Both presets are Creation Kit exports using only Starfield.esm assets. Only
appearance changes; names, voices, dialogue, and quests stay untouched.

- Starfield.esm/00005983.npc  (Sarah Morgan)
    Changes Sarah's hairstyle so you can confirm the framework is active at a
    glance.
- Starfield.esm/000059A7.npc  (Andreja)
    Applies a full composite appearance preset (hair, blue eyes, eye shape,
    body morph, and face detail layers).

Install & verify
----------------
1. Install this archive with MO2 or Vortex as a separate mod alongside the
   OSF Identity main file.
2. Fully exit Starfield if it is running, then launch through SFSE.
3. Check Sarah Morgan or Andreja in-game, or verify the startup summary in:
     Documents/My Games/Starfield/SFSE/Logs/OSF Identity.log

Removing the example pack
-------------------------
Disable or uninstall this mod in your mod manager and fully restart Starfield.
The pack folder is intentionally named "zzz_OSF_Example_Pack" so any other
valid pack targeting Sarah or Andreja wins alphabetically even if you forget
to disable this example.

Making your own pack from this template
---------------------------------------
1. Rename "zzz_OSF_Example_Pack" to a unique pack name (for example
   "My_Sarah_Look"). When multiple packs target the same NPC, the
   alphabetically earliest pack folder name wins.
2. Place Creation Kit / CharGenMenu .npc exports or CharGenMenu Version 2
   .json exports under:
     SFSE/Plugins/OSFIdentity/Packs/<YourPack>/<OwningPlugin>/<LocalFormID>.<npc|json>
3. Keep the preset files loose (OSF Identity does not read BA2 archives) and
   match the target NPC's race and sex.

See Docs/OSF Identity/AUTHOR_GUIDE.md in the main download for the full pack
specification.
