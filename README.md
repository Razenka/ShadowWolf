# ShadowWolf

A non-combat wolf companion for Skyrim Special Edition. Project lead and mod author: Razenka; AI-assisted development with ChatGPT (OpenAI), including substantial generated code and UI contributions.

Tested runtime: Skyrim SE 1.5.97 / SKSE 2.0.20. Source snapshot: DLL phase 9m, UI phase 9n.

## Build

Use Windows x64, Visual Studio 2022 (MSVC, C++23) and xmake 3.0.1 or later with the original ClibDT dependency setup. The original, unmodified `xmake.lua` and Magelight API header are included.

Set `CLIBDT_COMMONLIB_SOURCE` to the compatible CommonLibSSE-NG checkout containing its `xmake.lua`. The intended upstream revision is `94faaed0c60eddd8347767f2d4d29a97c93bde8c`. If required by that setup, point `CLIBDT_CLIBUTIL_SOURCE` and `CLIBDT_XBYAK_SOURCE` to the matching checkouts. Build using the ClibDT configuration for SE 1.5.97. `CLIBDT_PROJECT_VERSION` defaults to 1.0.0; the original build script enables package locks.

This is a release-candidate source snapshot, not yet verified complete corresponding source. The actual shared dependency build script, exact dependency versions/lock and build options used for the shipped DLL have not been supplied. A clean Windows build has not been reproduced. Do not treat other runtimes in the build script as tested compatibility. The Magelight header is user-supplied; its full byte comparison with the tagged upstream header is pending. Complete the corresponding source and required notices before public binary distribution.

`src/` contains the plugin source and resource template; `papyrus/` contains the script source; `data/` contains editable UI and configuration files. Separate artwork and game data are in the mod package; verify any additional required corresponding source before publication.

## License

GPL-3.0-or-later for code carrying that notice; see `LICENSE.txt` and `THIRD_PARTY_NOTICES.txt`. Third-party components retain their applicable terms. The Magelight SDK notice is in `licenses/MagelightUI-MIT.txt`.
