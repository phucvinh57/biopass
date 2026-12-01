# Biopass website

The site presents Biopass, compares biometric sign-in options, and hosts a walkthrough of the desktop app. Cloudflare Workers Static Assets serves the site at [biopass.phucvinh57.dev](https://biopass.phucvinh57.dev/).

## Build and preview

Run from `site/`. The build renders the walkthrough to `out/biopass-demo.mp4` and copies the website assets into `dist/`. The video is not deployed with the site: it is served from the shared `packages` R2 bucket at [packages.phucvinh57.dev/biopass/biopass-demo.mp4](https://packages.phucvinh57.dev/biopass/biopass-demo.mp4).

```sh
bun install --frozen-lockfile
bunx remotion browser ensure
bun run build
bun run dev
```

Run `bun run deploy` with Wrangler authenticated to the Cloudflare account that manages `phucvinh57.dev`.

## Edit the walkthrough

The 35-second `BiopassDemo` composition uses UI captures with fictional data. The camera, fingerprint scans, and Linux sign-in are staged. The export uses on-screen English captions and has no audio.

```sh
bun run studio
bun run render
```

The rendered video is `out/biopass-demo.mp4`. Run `bun run upload-demo` to publish it.

## Recreate the UI captures

Capture builds the neighboring `app/` in a temporary directory. Playwright opens that build on loopback with Tauri's browser mocks and writes the captures to `public/captures/`.

```sh
PLAYWRIGHT_BROWSERS_PATH=0 bunx playwright install chromium
bun run capture
```
