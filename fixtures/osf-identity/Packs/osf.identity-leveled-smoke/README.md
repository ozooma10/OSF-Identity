# OSF Identity leveled-NPC smoke fixtures

Synthetic Creation Kit `.npc` fixtures built from base-game `Starfield.esm`
records for leveled-clone inheritance, recovery fault injection, and
missing-headpart rejection tests.

- `000124AD.npc`: vanilla male fixture with 15 AVM layers (leveled clone template).
- `000124A4.npc`, `0029A8EB.npc`: vanilla multi-layer AVM fixtures (used by recovery fault tests).
- `000124B8.npc`: male fixture with one synthetic missing headpart
  (`SyntheticMissing_Hair`) to verify fail-closed skip behavior.
