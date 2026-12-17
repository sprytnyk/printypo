---
name: release
description: Prepare or publish a Printypo release when the user asks to ship a version. Covers the signed tag, x64 and ARM64 AppImage archives, local signing and release notes.
---

# Release Printypo

Follow the user's permissions for commits, pushes, downloads and publication.
For a rehearsal, run **Release AppImages** manually on the requested branch.
Only publish artifacts from a successful tag push.

## Prepare the version

- Check `git status --short --branch` on `master`. Keep unrelated changes and
  `AGENTS.md` out of the release. Check the commits since the previous tag.
- Choose the next unused `vX.Y.Z` tag. It sets the app version and archive
  names. Check the README against user-visible changes.
- Run the tests and pre-commit checks in [README.md](../../../README.md#tests).
  Build with the release preset and run
  `QT_QPA_PLATFORM=minimal PRINTYPO_NO_CUPS=1 build/release/printypo --startup-probe`.
  Check that the JSON reports `ready` as true.

## Tag and verify

Tag the verified release commit with a clean working tree. Replace X.Y.Z
with the release version throughout. Stop if the rebuilt app reports a
different version.

```sh
git verify-commit HEAD
git tag -s -u 0x5CAFBA6459067347 -m 'Printypo X.Y.Z' vX.Y.Z
git tag -v vX.Y.Z
cmake --build --preset release
test "$(build/release/printypo --version)" = "printypo X.Y.Z"
git push origin master
git push origin refs/tags/vX.Y.Z
```

Find the **Release AppImages** run for the tag and check its commit against
`git rev-parse HEAD`. Wait for all jobs to pass. Stop on a failed check or
rejected push. Never move a published tag.

## Download and sign

On the machine that holds the release key, download the artifact into an
empty directory. Replace RUN_ID with the ID of the successful tag run.

```sh
gh run download RUN_ID -n printypo-release -D build/release-vX.Y.Z
cd build/release-vX.Y.Z
```

Check that `SHA256SUMS` lists only `Printypo-X.Y.Z-x86_64.tar.gz` and
`Printypo-X.Y.Z-aarch64.tar.gz`. Use `tar -tvzf` to check that each archive
contains a single executable AppImage with the matching name.

Verify the hashes, sign the manifest and check that the signature belongs
to key `0xC00C0F0D647BD3C6`.

```sh
sha256sum --strict -c SHA256SUMS &&
  gpg --local-user 0xC00C0F0D647BD3C6 --armor --detach-sign SHA256SUMS &&
  gpg --verify SHA256SUMS.asc SHA256SUMS
```

## Publish

Write `RELEASE_NOTES.md` in the download directory. Summarize the changes
since the previous release. Lead with any breaking changes to projects,
preferences or printing. Include installation and checksum verification steps.

If the user hasn't specified whether to publish or save a draft, ask first.
For a draft, add `--draft` to the command.

```sh
gh release create vX.Y.Z --verify-tag --title 'Printypo X.Y.Z' \
  --notes-file RELEASE_NOTES.md ./*.tar.gz SHA256SUMS SHA256SUMS.asc
```

Check the release URL, draft status and all four assets with
`gh release view vX.Y.Z --json url,isDraft,assets`.
