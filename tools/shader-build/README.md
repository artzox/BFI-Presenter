# shader-build

`build_shaders.py` compiles the DX add-on's shaders while it is built (`dx/build_mingw.sh` calls it) and puts them into the add-on, so a game's
first start doesn't have to: that took 23 to 32 s of black screen on a fast PC, more while a game loads. It needs Wine and Microsoft's compiler
(`D3DCOMPILER=<path>/d3dcompiler_47.dll`). Without them the add-on is built as before and compiles its shaders at the first start. The add-on uses
the built-in ones only if they are for its very source; `tools/d3d12-test` checks that.
