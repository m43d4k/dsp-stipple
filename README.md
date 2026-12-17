# Stipple

Sine / Pulse / Noise の3音源を備えた、外部 MIDI シーケンサー向けのモノフォニックシンセサイザー。Bitwig Studio 向けの CLAP 版を標準とし、VST3 版も選択できる。

## 動作環境

- macOS 15.0 以降
- Apple Silicon（arm64）
- CLAP または VST3 対応 DAW

## インストール

[GitHub Releases](../../releases) から ZIP ファイルをダウンロードし、展開したプラグインを以下のフォルダに配置する。

- CLAP（推奨） `Stipple.clap` → `~/Library/Audio/Plug-Ins/CLAP/`
- VST3（任意） `Stipple.vst3` → `~/Library/Audio/Plug-Ins/VST3/`

## 使用方法

DAW のインストゥルメントトラックに Stipple を読み込む。

全20項目がオートメーションと状態保存に対応する。CLAP 版では Mode と Pitch Env を除く18項目に Bitwig の Modulators から変調をかけられる。変調を外すと保存対象の基本値に戻る。Probability は Note On で判定し、Jitter は新しい遅延を選ぶときの値を使う。Gate では対応する Note Off にも同じ遅延がかかる。

Max for Live 版や別のプラグイン形式から移行する場合は、移行先の形式を別インスタンスとして読み込み、設定値を移す。

## MIDI

発音モードを切り替える。

- Trigger：Note On で発音し、Decay で音の長さを決める。
- Gate：MIDI ノートの長さに従って発音する。

## SOUND

Sine / Pulse / Noise の各音源を独立して調整する。

| Parameter | Description |
| --- | --- |
| Mix | 音源の音量 |
| Attack | 立ち上がり時間 |
| Decay / Release | 減衰時間 |
| Width | パルス幅 |
| Color | ノイズの明暗 |

## PITCH

Sine / Pulse 共通のピッチを調整する。

| Parameter | Description |
| --- | --- |
| Pitch | ピッチ調整（±24 st） |
| Detune | ピッチの微調整（±50 cents） |
| Pitch Env | ピッチエンベロープのオン／オフ |
| Amount | ピッチ変調量（±48 st） |
| Decay | ピッチの減衰時間 |

## ERROR

| Parameter | Description |
| --- | --- |
| Probability | 発音確率（0〜100%） |
| Jitter | 発音タイミングのランダムな遅延（0〜5 ms） |

## OUT

出力音量を調整する。

## トラブルシューティング

macOS によってプラグインの読み込みがブロックされた場合は、以下のコマンドを実行し、DAW で再スキャンする。

```sh
xattr -rd com.apple.quarantine ~/Library/Audio/Plug-Ins/CLAP/Stipple.clap
```

## ビルドとテスト

### 開発環境

- CMake 3.22 以上
- C++17 対応コンパイラー
- Ninja
- codesign
- Git（サブモジュール取得用）
- JUCE 9.0.6 と clap-juce-extensions（初回構成時に自動取得）

### ビルド

`mise run build` で macOS arm64 向けの CLAP 版と VST3 版をビルドする。初回は uv で `.venv` を作成する。リリース準備・公開時も同じ `build/primary` を使用し、配布 ZIP は `build/release` に出力する。

CMake を直接実行する場合は以下の手順を使う。

```sh
cmake -S . -B build/primary -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/primary
```

VST3 版も作る場合は構成時に `-DSTIPPLE_BUILD_VST3=ON` を追加する。

### テスト

```sh
ctest --test-dir build/primary --output-on-failure
```

### 成果物

- `build/primary/Stipple_artefacts/Release/CLAP/Stipple.clap`
- `build/primary/Stipple_artefacts/Release/VST3/Stipple.vst3`（VST3 有効時）

### ローカルの JUCE を使用する場合

```sh
cmake -S . -B build/primary -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DFETCHCONTENT_SOURCE_DIR_JUCE=/path/to/JUCE-9.0.6
```

## 仕様

詳細は [SPEC.md](SPEC.md) を参照。

## 制作者

[m43d4k](https://github.com/m43d4k)
