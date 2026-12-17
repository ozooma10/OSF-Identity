OSF Identity - Appearance Pack Maker & Local-PC Helper
======================================================

Build, audit, edit, and troubleshoot OSF Identity appearance packs without
manually creating folder trees or looking up Starfield FormIDs.

Web App (GitHub Pages):  https://ozooma10.github.io/OSF-Identity/
Offline Copy:            OSF-Identity-Pack-Maker.html (100% local, zero internet)


1. Visual Pack Maker (Web or Offline HTML)
------------------------------------------
Double-click OSF-Identity-Pack-Maker.html (or OSF-Identity-Pack-Maker.cmd)
or open the GitHub Pages link in Edge, Chrome, or Firefox.

Built for Nexus pack authors and players alike:
- Drop one or many CharGenMenu .json, CK .npc, or Nexus preset .zip files.
- Drop an existing OSF Identity pack .zip (or click "Open Pack Folder...") to
  reopen and edit an existing pack with all NPCs already assigned. Drop 2+ packs
  together to launch the Multi-Pack Conflict Resolver, see which pack wins
  alphabetically in Starfield, pick your favorite look per NPC, and export a
  merged 00_ personal override or minimal conflict patch.
- Duplicate any valid preset onto multiple NPCs with one click.
- Auto-match batch drops with one click, or pick from 760 verified NPCs across
  Starfield, Shattered Space, Trackers Alliance, official updates, and Terran
  Armada (plus scan any modded .esm/.esp/.esl locally).
- Preflight audit flags required mod plugins (.esm/.esp/.esl), face sliders
  the base game doesn't have, custom loose face textures (.dds not in vanilla
  Starfield), missing body morphs, and generic pack folder names — with
  per-dependency NPC attribution, 1-click dependency filtering, and a multi-NPC
  roster toolbar (status filters, search, Compact View, Remove Invalid, Clear).
- Built-in "Inspect & tweak preset" panel and 1-click fixes: inspect hair/eye/
  skin/body details, headparts, and face layers with RGB color swatches; fix
  UTF-8 BOMs, wrong .json/.npc extensions, missing/duplicate Dependencies,
  duplicate HeadParts, unquantized tint intensities, and extra face sliders
  (distinguishing lossless 0-value sliders from non-zero ones); tweak layer
  colors/intensities, remove unwanted layers or mod headparts, and adjust body
  weights/regions with per-preset Reset to Original.
- One-click "Copy Nexus BBCode" generates paste-ready Requirements & Included
  NPCs markup for your Nexus mod page, with optional editable Nexus URL links
  and per-NPC subset requirement notes.
- Optional FOMOD installer export for multi-NPC packs (2+ NPCs) generates
  MO2/Vortex per-NPC checkboxes grouped by category with per-NPC requirements,
  while still supporting manual extraction and round-trip reopen in Pack Maker.
- Built-in "Log Inspector" tab decodes OSF Identity.log to show active winner
  counts, alphabetically shadowed packs, runtime warnings, and exact fixes for
  skipped presets.


2. Running Inside Mod Organizer 2 (Live Load-Order Bridge)
----------------------------------------------------------
Two ways to connect Pack Maker live to your active MO2 profile:

Option A — Native MO2 Tool Plugin (recommended if you want a Tools menu entry):
  1. Copy mo2-plugin\osf_identity_pack_maker.py (and OSF-Identity-Pack-Maker.html
     next to it, or pick its location once when prompted) into <MO2>\plugins\.
  2. Restart MO2 and open Tools (puzzle icon) -> OSF Identity Pack Maker.
  3. Does NOT lock MO2 while open, and "Save Pack as MO2 Mod" creates & enables
     a clean standalone mod folder in MO2 automatically (preserving meta.ini).

Option B — MO2 Executable (zero plugin install, works under USVFS):
  1. In MO2, open Modify Executables -> Add from file... -> select
     OSF-Identity-Pack-Maker.cmd (no arguments needed).
  2. Click Run in MO2. Because MO2 runs it inside USVFS, the helper
     automatically starts a private 127.0.0.1 loopback bridge and opens
     OSF-Identity-Pack-Maker.html connected directly to your active MO2 profile.
  3. Click "Finish & Unlock MO2" in the browser bar when done.

You can also run live checks outside MO2 (e.g. Vortex or manual Data installs):
  .\osf-pack-maker.ps1 -Serve

When connected to your live load order, Pack Maker unlocks:
- Live plugin & texture verification: every required .esm/.esp/.esl is checked
  against your active Plugins.txt + virtual Data\ (Enabled / Disabled / Missing),
  and custom loose .dds face textures are verified in Data\Textures\.
- Live active-pack conflict warnings: warns immediately if another enabled pack
  in Data\SFSE\Plugins\OSF\Identity\Packs\ already targets the same NPC and beats
  your pack name alphabetically (with a 1-click "Use 00_ priority" fix).
- Direct browsing without hunting folders: browse & add exported CharGenMenu
  presets, load any (or all) active MO2 packs directly into the Conflict Resolver,
  and scan enabled modded .esm/.esp/.esl plugins straight from virtual Data\.
- 1-click direct save (creates an enabled MO2 mod with the native plugin, or
  writes BOM-free files to Data\SFSE\Plugins\OSF\Identity\Packs\<PackName>\ under
  USVFS, with overwrite protection) and live OSF Identity.log inspection.


3. Local-PC Windows Helper (osf-pack-maker.ps1 / .cmd)
------------------------------------------------------
Works on built-in Windows PowerShell 5.1 and PowerShell 7+. Handles local PC
tasks the browser sandbox cannot touch:

  Interactive toolbox menu:
    .\osf-pack-maker.ps1 -Menu

  Launch Pack Maker connected to live MO2 / Starfield load order:
    .\osf-pack-maker.ps1 -Serve

  Find your exported CharGenMenu / CK presets across Documents, Data, & MO2:
    .\osf-pack-maker.ps1 -FindPresets
    .\osf-pack-maker.ps1 -FindPresets -Explore

  Diagnose your latest OSF Identity.log automatically:
    .\osf-pack-maker.ps1 -CheckLog

  Scan all installed packs for alphabetical conflicts & missing mod plugins:
    .\osf-pack-maker.ps1 -CheckConflicts -ModsPath "C:\Modding\Starfield\MO2\mods"

  Install a Pack Maker ZIP straight into MO2 and immediately check conflicts:
    .\osf-pack-maker.ps1 -InstallZip .\My_Pack.zip -ModsPath "C:\Modding\Starfield\MO2\mods"

  Unpack .json/.npc presets from a downloaded Nexus .7z or .rar archive:
    .\osf-pack-maker.ps1 -ExtractArchive .\PresetDownload.7z

Drag & drop onto OSF-Identity-Pack-Maker.cmd:
- Drag OSF Identity.log   -> instant log diagnosis
- Drag a Nexus .7z / .rar -> extracts .json/.npc presets beside the archive
- Drag a Pack Maker .zip  -> installs into MO2 (when XSE_SF_MODS_PATH is set)
- Run via MO2 Executable  -> auto-detects USVFS and starts the live MO2 bridge
- Double-click outside MO2 -> opens offline OSF-Identity-Pack-Maker.html in your browser
