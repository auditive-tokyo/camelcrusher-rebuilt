# camelcrusher-rebuilt

lostlessvisuals/camelcrusher-rebuilt の個人 fork（origin は `auditive-tokyo/camelcrusher-rebuilt`）。
古い Ableton Live のセッションに入っている VST2 の CamelCrusher をそのまま開けるようにしつつ、Apple Silicon で動く AU / VST3 / VST2 を作る。
JUCE は使っていない。形式ごとのラッパー（`src/modern_vst3`、`src/modern_au`、`src/compat_vst2`）を手で書き、DSP と状態は `src/core` にまとめている。

## 最初に読むもの

- `docs/CURRENT_HANDOFF.md`：今の状態
- `docs/LEARNINGS.md`：互換性まわりの大きな作業の前に

## 守ること

- **パッケージとして公開しない**（元の Camel Audio の素材や名前を含むため）。公開する場合は、権利者など然るべきところに確認を取る。
- 古い VST2 の ID（`CaCr`）、パラメータの並び（17 個）、プリセットの保存形式は、古いセッションを開くために元と合わせてある。変えない。
- 互換性に関わる定数（VST2 の ID、パラメータの並び、chunk の読み書き）は一か所にまとめておく。
- DSP のコア（`src/core`）は、各形式のラッパーから切り離しておく。
- DSP（`src/core/ModernProcessor.cpp`）は、元のプラグインを REA（Ghidra）で静的解析した結果をもとに書き直したもの。元のバイナリや逆コンパイル結果はこのリポジトリに入れない。入れるのは、分かったアルゴリズムを自分で書き直したコードだけ。
  - 解析の作業フォルダ `camelcrusher-re/` は手元にだけあり、`.gitignore` でフォルダごと除外している。この除外を外さない。
- 個人の fork なので、`main` に直接コミットして push してよい。リリース用のブランチは別に切る。
- 元のリポジトリにコントリビュートするときは、`CLAUDE.md` のようなこの fork だけのファイルを外したブランチを作る。

## ビルドとテスト

- ビルド（Debug）：`cmake -S . -B build && cmake --build build -j8`
- テスト：`ctest --test-dir build --output-on-failure`
- 品質チェック：`tools/check.sh [check|lint|test|all]`
  - `lint` は自分のコード（`src`、`include`、`tests`。SDK は除く）を、警告を強めて構文チェックする。
  - 使われていない include のような clangd の指摘は拾えない（clang-tidy が要るが、入れていない）。
- 試聴用：`cmake -S . -B build-release -DCMAKE_BUILD_TYPE=Release && cmake --build build-release -j8` のあと、`CAMELCRUSHER_BUILD_DIR=$PWD/build-release tools/install_dev_vst3.sh`。
  - 入る先は `~/Library/Audio/Plug-Ins/VST3`。外すときは同じスクリプトに `uninstall` を付ける。
  - VST2 は使わないので入れない。
- Live のセッションからテスト用のデータを取り出す：`python3 tools/extract_camelcrusher_fixture.py <fixture.als> --pretty -o tests/fixtures/<name>.json`

## SonarCloud

- GitHub と連携した自動解析で動いている。解析する範囲は `.sonarcloud.properties` で決めている（`src`、`include`、`tests`。同梱の SDK は除く）。
- 自動解析は `sonar-project.properties` を読まない。範囲を変えるときは `.sonarcloud.properties` を直す。
