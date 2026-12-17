# OSF Identity release-page kit

Nexus-page artwork and copy for OSF Identity. The installable release archives
are built separately by `tools/build-release.ps1`.

Keep `nexus-page.bbcode` in step with the main `README.md`.

## Contents

| File | Size | Use |
| --- | ---: | --- |
| `branding/osf-identity-patch.{svg,png}` | 1024x1024 | Nexus main image / thumbnail |
| `branding/osf-identity-patch-emblem.{svg,png}` | 1024x1024 | Wordmark-free patch / avatar |
| `branding/osf-identity-header.{svg,png}` | 1600x520 | Top-of-description banner |
| `branding/osf-identity-emblem.{svg,png}` | 512x512 | Standalone transparent mark |
| `section-headers/svg/*.svg` | 1300x130 | Editable section-divider sources |
| `section-headers/*.png` | 1300x130 | Nexus-ready section dividers |
| `nexus-page.bbcode` | - | Paste-ready page copy |

The SVGs are the editable sources; the PNGs are rendered deliverables.

## Suggested Nexus metadata

- **Title:** `OSF Identity - Custom NPC Appearances`
- **Summary:** `Applies CharGenMenu and Creation Kit appearance presets to NPCs without a patch plugin or console commands. Presets aren't included, so you'll need an appearance pack or your own.`
- **Main image:** `branding/osf-identity-patch.png`
- **Main file:** `OSF-Identity-<version>.zip`
- **Optional file:** `OSF-Identity-<version>-Pack-Maker.zip`
- **Nexus requirements:** Address Library for SFSE Plugins (3256); OSF Settings
  (18326), noted as `Optional. Needed to open the in-game manager.`
- **Off-site requirement:** SFSE, `https://sfse.silverlock.org/`

## Before publishing

1. Publish the showcase pack and replace `{{SHOWCASE_PACK_NAME}}` and
   `{{SHOWCASE_PACK_URL}}`.
2. Upload a before/after screenshot for `{{BEFORE_AFTER_IMAGE_URL}}`.
3. Make the GitHub repository public (the page links to its source, guides, and
   issue tracker) and enable GitHub Pages for the web version of Pack Maker.
4. Upload the header and six section PNGs to the Nexus gallery and replace every
   `{{..._IMAGE_URL}}` token.
5. Preview the page in desktop and narrow layouts.

## Re-rendering PNGs

Render the SVGs at their declared pixel dimensions with a transparent
background.
