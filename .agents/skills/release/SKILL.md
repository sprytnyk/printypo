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
  The first planned release of the rewrite is `v2.0.0`.
- Set X.Y.Z in `CMakeLists.txt`. Check the README against user-visible changes.
- Run the tests and pre-commit checks in [README.md](../../../README.md#tests).
  Build with the release preset and run
  `QT_QPA_PLATFORM=minimal PRINTYPO_NO_CUPS=1 build/release/printypo --startup-probe`.
  Check that the JSON reports `ready` as true.

## Tag and verify

Commit the version changes with a signed `chore(release): ...` commit.
Verify the commit and the signed tag before pushing either. Replace X.Y.Z
with the release version throughout.

```sh
git verify-commit HEAD
git tag -s -u 0x5CAFBA6459067347 -m 'Printypo X.Y.Z' vX.Y.Z
git tag -v vX.Y.Z
git push origin master
git push origin refs/tags/vX.Y.Z
```

Find the **Release AppImages** run for the tag and check its commit against
`git rev-parse HEAD`. Wait for all jobs to pass. Stop on a failed check or
rejected push. Never move a published tag.

## Sign and publish

Follow [Releases](../../../README.md#releases) to download `printypo-release`
into an empty directory. Expect `SHA256SUMS`, `Printypo-X.Y.Z-x86_64.tar.gz`
and `Printypo-X.Y.Z-aarch64.tar.gz`. Check that the manifest names exactly
those two archives before verifying the hashes. Use `tar -tvzf` to check that
each archive contains a single executable AppImage with the matching name.
Sign the verified manifest locally and check the signature against key
`0xC00C0F0D647BD3C6`.

Write short notes from the changes since the previous release. Lead with any
breaking changes to projects, preferences or printing. Include installation
and checksum verification steps. For the README publication command, replace
`--generate-notes` with `--notes-file RELEASE_NOTES.md`. Confirm publication
or draft status with the user if unspecified. Check the release URL and all
four assets with `gh release view vX.Y.Z --json url,isDraft,assets`.
