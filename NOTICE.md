# Notices

This repository holds the PS5 port's own code and build scripts. It contains no game data, no code translated from the
game, no Sony software and no keys.

The repository is released under the GNU General Public License v3 (see [LICENSE](LICENSE)), because the port builds on
and links GPL code.

- **Compatibility host and recompiler setup**: [phys-winner/pc_decomp_ut3](https://github.com/phys-winner/pc_decomp_ut3)
  (GPL-3.0-or-later; its own third-party notices apply). It is not copied here, except for the context lines of
  `patches/upstream-kernel32-formatmessagew.patch` and the patterns in `tools/build_host.py`.
- **ps5/glesvk**: copy of the author's GLES-PS5-GPU layer (BSD 2-Clause, text below).
- **PS5 toolchain, payload SDK and Vulkan driver**: mihawk-99/PS5_Vulkan, PS5_PayloadSDK and PS5_Mesa. A built title
  links their code: share built titles only together with what their licences require.
- **DXVK** (zlib), **SDL3** (zlib), **OpenAL Soft** (LGPL), **MojoShader** (zlib), **pcrecomp** (MIT), **dlmalloc**
  (MIT-0): linked into a built title.
- **Performance panel** (`ps5/dxvk/perf_panel.h`): look and 10-second history adapted from
  [r4dius/outrun2-decomp](https://github.com/r4dius/outrun2-decomp), MIT; its notice is at the top of the file.

Unreal Tournament 3 and its content belong to their owners. This is an unofficial fan project, not affiliated with or
endorsed by Epic Games or Sony. You need your own copy of the Steam version.

## GLES-PS5-GPU licence

```
BSD 2-Clause License

Copyright (c) 2026, tibelchior

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are met:

1. Redistributions of source code must retain the above copyright notice, this
   list of conditions and the following disclaimer.

2. Redistributions in binary form must reproduce the above copyright notice,
   this list of conditions and the following disclaimer in the documentation
   and/or other materials provided with the distribution.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE
FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER
CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY,
OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
```
