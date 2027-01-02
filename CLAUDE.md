# camelcrusher-rebuilt

lostlessvisuals/camelcrusher-rebuilt の個人 fork（origin は `auditive-tokyo/camelcrusher-rebuilt`）。
古い Ableton Live のセッションに入っている VST2 の CamelCrusher をそのまま開けるようにしつつ、Apple Silicon で動く AU / VST3 / VST2 を作る。
JUCE は使っていない。形式ごとのラッパー（`src/modern_vst3`、`src/modern_au`、`src/compat_vst2`）を手で書き、DSP と状態は `src/core` にまとめている。

## 最初に読むもの

- `docs/CURRENT_HANDOFF.md`：今の状態
- `docs/LEARNINGS.md`：互換性まわりの大きな作業の前に

## 守ること

- 配布は GitHub Releases だけで、無料、未署名（アドホック署名）、公証なし。使う人の自己責任で使ってもらう。
  - **Developer ID で署名しない。** 元の Camel Audio の名前や素材を含むため、問題になったときに Developer ID が取り消されると、同じ ID で署名したほかの製品まで動かなくなる。
  - リリースノートと README には、「非公式で、Apple / Camel Audio とは関係ない」という一文を必ず入れる。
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

## CI とリリース（GitHub Actions、BoomBaby と同じ流れ）

- `quality-check.yml`：`release` 以外への push で、ビルド、テスト（カバレッジ付き）、lint（報告だけ）、SonarCloud の解析を行う。
  - SonarCloud は CI から解析する。自動解析（Automatic Analysis）は切っておく（両方が有効だと CI の解析が失敗する）。
  - 解析する範囲は `sonar-project.properties`（`src`、`include`、`tests`。同梱の SDK は除く）。リポジトリの secret `SONAR_TOKEN` が要る。
- `create-pr.yml`：`main` に出荷物（`src`、`include`、`cmake`、`packaging`、`CMakeLists.txt`）の変更が入ると、`main` → `release` の PR を作る（変更点の一覧つき）。
- `release.yml`：`release` への push で `tools/build_macos_release.sh` を走らせ、インストーラ（.pkg）、アンインストーラ、SHA256SUMS を GitHub Release（タグ `v<バージョン>`）に上げる。
- `retry-when-no-runner.yml`：`Release` と `Quality Check` が、macOS のマシンに空きがなくて打ち切られたときだけ、空くまで再実行を繰り返す（ubuntu で動く）。
  - ほかの理由の失敗、キャンセル、同じブランチに新しい実行があるときは、再実行しない。止めたいときは、待っている実行をキャンセルする。
- バージョンは `cmake/CamelCrusherMetadata.cmake` の `CAMELCRUSHER_RELEASE_VERSION` と `CAMELCRUSHER_RELEASE_BUILD`。リリースのたびに上げる（タグが重なるため）。
