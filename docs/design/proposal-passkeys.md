# Passkeys in Bitwarden

*Status: proposal (2026-11-30). Scope chosen by Caio: bump upstream for Ladybird's passkey work, give Superbird its own
keychain store, and let Bitwarden hold passkeys.*

## What upstream already does

Ladybird ships WebAuthn in the engine and the browser process: `navigator.credentials.create/get`, `PublicKeyCredential`
with the Level 3 JSON helpers and `getClientCapabilities`, conditional mediation, a built-in platform authenticator
(`WebView::AuthenticatorManager` plus a `PlatformAuthenticatorBackend`, which on macOS keeps P-256 keys as generic
password items in the login keychain and verifies the user with LocalAuthentication), USB security keys over CTAP2
(`WebView::SecurityKeySession`), hybrid (phone by QR code) since 2026-11-30, the Qt `PasskeyPopover`, and a passkeys
list in `about:settings`. None of that needs an Apple entitlement. Superbird does not re-implement any of it. The spec
gaps upstream still marks FIXME (signal APIs, `prf`, `largeBlob`, related origins) are left to upstream.

## What Superbird adds

1. **Its own keychain store.** Upstream keeps passkeys under the keychain service `Ladybird Passkeys`. Superbird must not
   share a store with stock Ladybird (ROADMAP rule 1), so a one-line patch renames the service to `Superbird Passkeys`.
2. **Bitwarden as a passkey store.** When Bitwarden is the active provider and unlocked, sign-in offers the passkeys in
   the vault (Bitwarden `login.fido2Credentials`, which other Bitwarden clients and phones create and sync), and new
   passkeys are saved to the vault.

## Process boundary

`AuthenticatorManager` runs in the Hub process. The Passwords module and the decrypted Bitwarden vault live in the Qt UI
process. Hub-to-UI IPC is asynchronous only, while the backend calls that read and write credentials are synchronous.
So the Hub keeps a mirror and the UI keeps it fresh:

```
Qt UI (Passwords module)                          Hub (AuthenticatorManager)
  BitwardenProvider: fido2Credentials  ──push──▶   CompositePasskeyBackend
    on unlock / sync / lock / write                  ├─ macOS keychain backend (upstream, "Superbird Passkeys")
                                                     └─ external mirror (Bitwarden passkeys, in memory)
  writes to the vault  ◀──request── store / update / remove of an external passkey
```

Seam (patch, kept small):

- `PlatformAuthenticatorBackend::set_wrapper(Function<OwnPtr<Backend>(OwnPtr<Backend>)>)`: lets the Hub wrap the
  platform backend before `AuthenticatorManager` uses it.
- `HubServer.ipc`: `superbird_set_external_passkeys(Vector<ExternalPasskey>)` and
  `superbird_external_passkey_written(u64 request_id, bool ok, Optional<ByteBuffer> credential_id)`.
- `HubClient.ipc`: `superbird_write_external_passkey(u64 request_id, ExternalPasskeyWrite)` (store, update, remove).
- `AuthenticatorManager::external_passkeys_did_change()` to drop its loaded credentials so the next ceremony reloads.

The composite backend lives in `overlay/` and does the routing: `load_credentials` returns keychain plus mirror, keyed
by credential ID; `has_credential`, `update_credential` and `remove_credential` go to whichever store owns the ID;
`verify_user` always goes to the macOS backend, so Touch ID or the Mac password still confirms every Bitwarden passkey.

## Saving a new passkey without losing it

`store_credential` must answer at once, but a Bitwarden write is a network call that can fail. A passkey that the site
registered and the browser then lost locks the user out, so:

1. A new passkey is always stored in the keychain first (synchronous and reliable), and `store_credential` returns that
   result.
2. When "Save new passkeys to Bitwarden" is on and Bitwarden is unlocked, the Hub asks the UI to write a copy to the
   vault. On success the UI pushes the new mirror, and the Hub removes the keychain copy. On failure the passkey stays
   in the keychain and the UI shows a notification bar saying it was saved on this Mac only.

## Private keys

Bitwarden stores `keyValue` as a base64 PKCS #8 P-256 key, the same form `PublicKeyCredentialSource.private_key` uses.
The mirror sends private keys to the Hub process only while Bitwarden is unlocked, and clears them on lock. The Hub is
a trusted browser process, not a renderer. Keys never reach WebContent. `protect_private_key` and
`unprotect_private_key` are no-ops for the mirror.

## Bitwarden mapping

| Bitwarden `fido2Credentials[i]` | `PublicKeyCredentialSource` |
|---|---|
| `credentialId` (UUID string, or `b64.` + base64url) | `id` (16 UUID bytes, or the decoded bytes) |
| `keyType` `public-key`, `keyAlgorithm` `ECDSA`, `keyCurve` `P-256` | only these are accepted |
| `keyValue` | `private_key` |
| `rpId`, `rpName` | `rp_id` |
| `userHandle` (base64url), `userName`, `userDisplayName` | `user_handle`, `user_name`, `user_display_name` |
| `counter` | `sign_count` (left at 0, as the built-in authenticator keeps no counter) |
| `discoverable` | `is_resident_credential` |
| `creationDate` | `creation_time` |

Every field is an EncString, encrypted with the cipher's item key when it has one, else the user or org key.

Writes need a field-preserving cipher update. `build_update_cipher_request` today rebuilds the whole cipher from
`NewLogin`, which drops `fido2Credentials`, custom fields, the folder and the item key, so updating a password from
Superbird erases any passkey in that item. That is fixed first: updates start from the cipher's raw JSON and replace
only the fields that changed.

A new passkey for a site goes into the existing login item when exactly one item matches the RP ID and user name and it
has no passkey yet (Bitwarden allows one per item), else into a new login item named after the RP.

## Settings

Under Passwords in `about:settings` -> Superbird: "Use passkeys from Bitwarden" (on) and "Save new passkeys to
Bitwarden" (on). The upstream passkeys list keeps showing only the keychain passkeys.

## Tests

- Unit (`tests/`): fido2Credentials parse and encrypt round trip, credential ID forms, field-preserving update keeps
  unknown JSON, composite routing (load merge, owner routing, keychain-first store, fallback on a failed write).
- WebDriver virtual authenticators stay on upstream's paths (the composite is not used in test mode).
- VM QA on amber-toad/teal-heron: create a passkey on webauthn.io with Bitwarden unlocked, confirm it appears in the
  Bitwarden web vault, sign in with it, lock Bitwarden and confirm it is no longer offered, and sign in with a passkey
  made by another Bitwarden client.

## Passkey tests in a VM

macOS asks for the account password (or Touch ID) before every passkey use, and test automation can't type it. A test
build can swap the platform for an in-memory authenticator that confirms the user without asking:

1. Configure with `-DSUPERBIRD_QA_PASSKEYS=ON` (only `SuperbirdPasskeyStore.cpp` rebuilds) and make a bundle with
   `scripts/macos-bundle.py`. `scripts/install.sh` refuses such a build, and release CI sets the option OFF.
2. Launch it with `SUPERBIRD_QA_PASSKEYS=1` in the environment, e.g.
   `open -n Superbird.app --env SUPERBIRD_QA_PASSKEYS=1 --args --profile ...`. The Hub logs
   "Test passkeys are on" when it takes over.

Passkeys made this way live in memory until the browser quits; Bitwarden passkeys work as usual on top of it.
Reconfigure with `-DSUPERBIRD_QA_PASSKEYS=OFF` before building anything you will use day to day.
