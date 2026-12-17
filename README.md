# AutoFill2（仮名）

AviUtl2用のフィルタプラグイン（.auf2）です。ロゴ・文字・図形・イラストの絵柄に沿って、始点から塗りが伸びていくアニメーションを、マスクなしで作ります。

開発中です。設計と進み具合は [docs/](docs/README.md) を見てください。

## ビルド

- Windows：Visual Studio 2022 と Windows SDK（fxc）、CMake、[aviutl2-cli](https://github.com/sevenc-nanashi/aviutl2-cli)
  - `au2 release` で `release/AutoFill2-v<版>.au2pkg.zip` ができます
- テスト（Linux / Windows）：`cmake -S . -B build -DAF2_BUILD_PLUGIN=OFF && cmake --build build && ctest --test-dir build`

GitHub Actions がPRごとにビルドし、.au2pkg.zip を成果物として付けます。

## ライセンス

MIT License（LICENSE）。同梱物：AviUtl ExEdit2 Plugin SDK（MIT、third_party/aviutl2_sdk）、stb（パブリックドメイン／MIT、third_party/stb）
