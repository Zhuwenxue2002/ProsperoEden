# Update check and self-update

These files come from the PS5 Native App Boilerplate (`examples/update-check` and
`examples/self-update`, boilerplate commit 2966cac).
`self_update_ps5.c` takes the paths of the helper, of the app's
`param.json` and of the sequence file from `SELF_UPDATE_HELPER_PATH`,
`SELF_UPDATE_PARAM_PATH` and `SELF_UPDATE_SEQUENCE_PATH` when they are defined.
ProsperoEden defines them (`headless/cmake/launcher.cmake`, `eden_paths.h`,
`headless/update_notice.cpp`) because its folder is not `/app0` once it runs
with filesystem access.

The helper in `headless/self_update_helper` reads ShadowMountPlus's
`/user/app/<TITLEID>/mount.lnk` before scanning the usual folders. It refuses
an image installation recorded in `mount_img.lnk`. It checks the ZIP directory
once and verifies the selected launcher's contract, API and required capabilities
both after extraction and before applying the update.

`swap_entries` replaces only the entries in the release. The player's own files
and the `assets/` folder of earlier versions stay in place. Failed restores
retain their work folder. See [recovery instructions](../../docs/INSTALL.md#going-back-to-the-previous-version).

In the kit itself, `self_update_check` also copies the catalog entry's
`release_notes` and `release_notes_truncated` into the offer (`notes`,
`notes_truncated`), for the update dialog's What's new view.
