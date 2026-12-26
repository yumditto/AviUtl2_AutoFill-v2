# InkSprout

ロゴ・文字・図形・イラストの絵柄に沿って、塗りが伸びていくアニメーションを作る、AviUtl2（AviUtl ExEdit2）用のフィルタ効果です。マスクやパスは要りません。オブジェクトに掛けるだけで動きます。

![塗りが文字に沿って伸びていく](docs/images/hero.gif)

- 絵の形に沿って伸びる。離れた部分は自動でつながる
- 速さ、進行度（0〜100%）、かかる時間の、どれでも動かせる
- 塗りを5つまで重ねられる。先端の光、水彩、液体、手描き、かけら、紙ふぶきなどの見た目も付けられる
- 点やレイヤーを動かすと、通った跡から塗りが広がる。ロゴからロゴへの切りかえもできる
- 触れ合ったイラストも、色の境目で分けて、色ごとに塗れる
- オブジェクトの終わりに合わせて、自動で消える
- プリセット55種類
- 計算は、止まった絵なら始めの1回だけ

![プリセットの一覧](docs/images/presets.png)

## 入れ方

AviUtl2 v2.1.22 以降が必要です。

1. [Releases](https://github.com/yumditto/AviUtl2_AutoFill-v2/releases) から `InkSprout-v….au2pkg.zip` をダウンロードする（解凍しない）
2. AviUtl2 のプレビューにドラッグして入れ、AviUtl2 を起動し直す
3. オブジェクトに「フィルタ効果の追加」から「InkSprout」を掛けて、再生する

使い方と全部の項目は [説明書](docs/manual.md) にあります。

## ビルド

- Windows：Visual Studio 2022、Windows SDK（fxc）、CMake、[aviutl2-cli](https://github.com/sevenc-nanashi/aviutl2-cli) を入れて `au2 release`。`release/` に `.au2pkg.zip` ができます
- テスト（Linux / Windows）：`cmake -S . -B build -DAF2_BUILD_PLUGIN=OFF && cmake --build build && ctest --test-dir build`

設計と決定事項の記録は [docs/](docs/README.md) にあります

## ライセンス

[MIT License](LICENSE)

使っている物：AviUtl ExEdit2 Plugin SDK（MIT、`third_party/aviutl2_sdk`）、stb（パブリックドメイン／MIT、`third_party/stb`。確認用の道具だけで使い、プラグインには入りません）
