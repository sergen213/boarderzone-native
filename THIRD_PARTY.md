# Third-party software

Local renderer changes include blending terrain layers and tracks before drawing opaque riders and keeping banner reflections independent of the cloth's vertex lighting. OpenGL keeps unrelated mesh uploads in the same scene so they share the shadow map. Both backends can apply bloom and exposure to the world before drawing the HUD. Vulkan can sample a sun disc, sky occlusion, bounced light and reflections against static course geometry, filter secondary rays, report the device-local heap budget and render hidden SDL offscreen captures without a presentation surface.

Local changes to the Hot Rod renderer: OpenGL uses paired timestamp queries and binds the window draw target before presenting resized frames. Both backends support rounding each color and alpha channel up when halving game textures in both dimensions, optional alpha-weighted color filtering for mipmaps, and linear texel filtering with nearest-level mip selection. They report only fresh GPU timings, measure draw passes separately during benchmarks and support mountain fog. The Vulkan backend adds optional static ray-query shadows, a shader variant, retained dynamic terrain uploads, dynamic scene depth and culling state, shared pipelines for equivalent blend equations, checked upload submission and synchronization of attachment writes across frames. See `third_party/hotrod/src/render_gl`, `third_party/hotrod/src/render_vk` and `third_party/hotrod/src/render`.

The native project is licensed under [GPL-3.0-or-later](LICENSE). `third_party/hotrod` contains the renderer contract, canvas, shaders, OpenGL and Vulkan backends from [sergen213/hotrod-native, 1900dc56a494867e5af72ccd9b7a46e5697fe968](https://github.com/sergen213/hotrod-native/tree/1900dc56a494867e5af72ccd9b7a46e5697fe968), under the same terms. The subset has a local top-level build file. It includes [volk](https://github.com/zeux/volk), copyright 2018–2026 Arseny Kapoulkine, under the [MIT license](third_party/hotrod/volk/LICENSE.md). Packaging includes the GPL and volk notices. Corresponding source must accompany any distribution as required by the GPL.

The program and source packages contain no original game data or original executable code. The two game names identify compatible user-supplied media. Upstream preservation projects were inspected for interoperability; see [repository audit](docs/repository-audit.md) and [reuse matrix](docs/reuse-matrix.md).

Optional Art Pack 2 (`BoarderZone-Native-Art-2.tar`) is distributed separately from the program. The enhanced artwork was prepared with LocalSR and Kandinsky ImageSR 2.0 Q8 (model: MIT; image decoder: Apache-2.0). Neither the model nor the artwork is bundled with the program. The project's GPL and the software licenses above do not grant rights to the artwork or sponsor marks.

The optional native snow effects draw on [dxu/wobble-fx, Snow, 23a6b012003b](https://github.com/dxu/wobble-fx/tree/23a6b012003b0ae1994ba65cafcb7a7c25182bf7/snow). The demo, its assets, Three.js and its other bundled dependencies are not included.

> MIT License
>
> Copyright (c) 2026 dxu
>
> Permission is hereby granted, free of charge, to any person obtaining a copy
> of this software and associated documentation files (the "Software"), to deal
> in the Software without restriction, including without limitation the rights
> to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
> copies of the Software, and to permit persons to whom the Software is
> furnished to do so, subject to the following conditions:
>
> The above copyright notice and this permission notice shall be included in all
> copies or substantial portions of the Software.
>
> THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
> IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
> FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
> AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
> LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
> OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
> SOFTWARE.

Build dependencies include [SDL3](https://github.com/libsdl-org/SDL) (zlib), [Qt 6](https://www.qt.io/licensing/open-source-lgpl-obligations) (dynamic Qt Widgets and platform plugins, plus Qt Network and the OpenSSL TLS plugin for art downloads; check each module's terms), [GLM](https://github.com/g-truc/glm) (MIT or Happy Bunny), [nlohmann/json](https://github.com/nlohmann/json) (MIT), [libarchive](https://github.com/libarchive/libarchive) (BSD-style), [unshield](https://github.com/twogood/unshield) (MIT), and [OpenSSL](https://github.com/openssl/openssl) (Apache 2.0 for version 3 and newer). Packaging uses linuxdeploy and appimagetool. Check the exact installed versions, bundled transitive libraries, license texts and source/relinking obligations before public distribution. Local development artifacts are not release approval.
