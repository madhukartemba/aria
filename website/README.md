# Website

<https://aria.madhukartemba.in>: one page of plain HTML, CSS and JS in `public/`, without a build
step and without requests to other sites. Cloudflare serves the files; there is no Worker code.

```bash
cd website
npx wrangler dev        # look at it on http://localhost:8787
npx wrangler deploy     # put it online (once before: npx wrangler login)
```

Say on the page only what is true today: what works, what is in testing and what is planned are
marked as such. Change the marks when that changes.

| File | What |
|---|---|
| `public/index.html` | The page |
| `public/display.bin.gz` | What the display shows, drawn by the firmware's own code: 30 pictures a second, 128 columns of 32 bits each. Made by `tools/display_frames.c` (command at its top); the scenes' first and last pictures are in `SCENES` in the page |
| `public/app-*.webp` | The speaker's web app with made-up music |
| `public/board.webp` | KiCad's picture of the board in `hardware/s31` |
| `public/outfit.woff2` | The font Outfit (SIL Open Font License 1.1) |
| `public/_redirects` | `/app` and `/app.json`: the newest phone app and its manifest on GitHub. Released apps look for updates there, so keep both. `/firmware.txt` and `/firmware/`: the same for the speakers ([docs/firmware-release.md](../docs/firmware-release.md)); every speaker has these addresses built in |
| `public/preview.png` | The picture that chats show for a link, 1200 x 630 |

`/seen.js` on the page counts visits anonymously. It comes from the separate `website-stats` Worker; the page works without it.
