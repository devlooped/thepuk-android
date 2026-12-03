# Security

## Reporting a vulnerability

Please **don't open a public issue** for security problems. Use GitHub's private reporting instead: the repo's **Security** tab → **Report a vulnerability**. Include what is affected, how to reproduce it, and what an attacker could do.

## What the puk stores on Android, and where

| Secret | Where | Who can get it |
|---|---|---|
| Grok Bot sign-in token | `thepuk_nvs.bin` in the app's private storage (`filesDir/thepuk`), **sealed** with a key built into the library | Other apps can't read the app's private storage. Anyone who gets the file (a rooted device, a backup the app allowed) and the library can unseal it |
| Optional xAI API key | Same | Same; the settings page only shows it masked |

The puk itself seals these with a per-device key in its eFuses. Android builds use the desktop simulator's fixed key instead, so on Android the protection is Android's app sandbox. The sample app turns backups off (`allowBackup="false"`); an app that embeds the library should do the same, or leave `filesDir/thepuk` out of its backups.

## Known limits, by design

- **The settings page has no login, and listens on 127.0.0.1 only.** Only apps on the same device can reach it, and any of them can, while thepuk runs.
- **HTTPS to Grok Bot and xAI is verified** against Android's own trusted certificates (gathered into one file for curl and the WebSocket client when the library starts).
- **Nothing is compiled in:** the Android build has no default Wi-Fi or key options.

## Unofficial protocol

thepuk uses the Grok Bot desktop app's private protocol with your own account. It doesn't bypass authentication, and it only does what the app can do for that account. Reports about the Grok Bot or xAI services themselves belong with those services, not here.
