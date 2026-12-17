# OSF Identity CharGenMenu JSON smoke fixtures

Synthetic CharGenMenu Version 2 `.json` fixtures built strictly from base-game
`Starfield.esm` IDs and FaceDB texture paths for offline parser, Pack Maker,
and runtime smoke tests.

- `00005983.json`: includes one synthetic `ExampleHairMod.esm` headpart and
  non-vanilla slider IDs to exercise dependency detection and fail-closed
  rejection.
- `00005638.json` and `000143A0.json`: base-game-only fixtures for zero-AVM and
  multi-layer AVM runtime tests.
