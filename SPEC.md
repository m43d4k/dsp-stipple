# Stipple 仕様書

## 概要

Stipple は、外部 MIDI シーケンサーで鳴らすモノフォニックシンセサイザーである。シーケンサーで発音位置とノート長を組み、Stipple でサイン波・パルス波・ノイズを組み合わせて、クリック、パルス、短いトーンの輪郭を作る。シーケンスの作成と後段のサチュレーションはホストや外部機材で行う。

標準形式は CLAP、任意の追加形式は VST3 とする。入出力は、ホストからのノートイベント入力1系統とステレオ音声出力1系統とする。左右には同じモノラル信号を出力する。

## 実装基盤

[JUCE 9.0.6](https://github.com/juce-framework/JUCE/releases/tag/9.0.6) と [clap-juce-extensions](https://github.com/free-audio/clap-juce-extensions/tree/cacbc07d54a86f35c2c4430ab37cdb57b6b746da) を固定して使う。UI、パラメーターの基本値、状態保存、音声エンジンを両形式で共有する。

CLAP ではネイティブノート入力を優先する。Note On のベロシティは 0〜1 のまま受け取り、0 も押鍵として扱う。Note Off と Note Choke はチャンネル、キー、Note ID で照合し、各欄の -1 はすべてに一致する。Choke は該当ボイスを即時消音し、保留中の該当イベントを取り消す。MIDI 入力は従来の FIFO を使う。

JUCE 9.0.6 の標準 VST3 ラッパーは、ノートイベントのサンプル位置を `MidiBuffer` に引き継ぐ。Note On／Off の `noteId` は変換時に失われるため、この経路の Gate は FIFO で対応する。以降の採用版で標準経路から両方の ID を取得できる場合は、ID による対応を使う。[JUCE の入力イベント処理](https://github.com/juce-framework/JUCE/blob/9.0.6/modules/juce_audio_plugin_client/juce_audio_plugin_client_VST3.cpp#L3707-L3715)、[ノートイベントの変換処理](https://github.com/juce-framework/JUCE/blob/9.0.6/modules/juce_audio_processors_headless/format_types/juce_VST3Common.h#L1509-L1521)

## ノート入力と発音モード

| モード | 発音 | 音の終わり方 |
| --- | --- | --- |
| Trigger | Probability を通過した Note On ごとに発音する。ノート番号でピッチ、ベロシティで発音の強さを決める。 | 各音源の Decay で減衰する。Note Off は発音に影響しない。 |
| Gate | 最初の有効な Note On でゲートを開く。ゲート中は選択中のノートのベロシティを目標レベルとする。 | 最後の有効なノートが離された時点でゲートを閉じ、各音源の Decay の値でリリースする。 |

- Trigger と Gate はそれぞれ1ボイスで、両方が常に入力に追従する。Mode は出力する側を切り替える。たとえば押鍵中に Gate へ切り替えると、すでにそのノートに追従していた Gate 側の音が出る。
- Gate で有効なノートが重なると、最後に押されたノートの音程とベロシティを使う。そのノートを離すと、まだ押されているうち最後のノートへ戻る。ゲートを開いたままの切り替えでは、ピッチエンベロープの減衰を継続する。
- Gate は、標準の VST3 入力経路で `noteId` を取得できる場合、ID を使って Note On と Note Off を対応させる。ID が利用できない場合（VST3 の `-1` など）は、同じ MIDI チャンネルとノート番号のうち、未対応で最も古い Note On に対応させる（FIFO）。Note Off に有効な ID があり、一致する Note On が見つからない場合、FIFO の候補は ID を取得できなかった Note On に限る。[Steinberg の Note On 仕様](https://steinbergmedia.github.io/vst3_doc/vstinterfaces/structSteinberg_1_1Vst_1_1NoteOnEvent.html)、[Note Off 仕様](https://steinbergmedia.github.io/vst3_doc/vstinterfaces/structSteinberg_1_1Vst_1_1NoteOffEvent.html)
- Probability で落ちた Note On も対応管理に含め、その Note Off では発音状態を変えない。
- Gate が保持する未対応 Note On の上限は128件とする。上限を超えたノートは Gate で発音を見送り、対応する Note Off が別のノートを解除することを防ぐ。FIFO では、同じチャンネル・音程に未対応の超過分がある間、そのチャンネル・音程の新規 Note On も超過分として扱い、対応順を保つ。最初の超過を診断できるようにし、Trigger の発音は続ける。

## Probability と Jitter

- **Probability** は Note On を受け付けた時点で判定し、判定結果は Trigger と Gate で共有する。0% では常に見送り、100% では常に通過する。Gate の保持上限はこの判定とは別に適用する。
- **Jitter** はイベントを0〜5 ms 遅らせる。Trigger は通過した各 Note On ごとに遅延を選ぶ。Gate はゲートを開くノートで遅延を選び、対応する Note Off と、そのゲートが開いている間に重なる有効ノートの Note On／Off に同じ遅延を適用する。
- 各モードで入力順を保つ。遅延後のサンプル位置が同じ場合は入力順に処理する。Gate の Note On と Note Off には同じサンプル数の遅延を加え、ノート長を維持する。
- Jitter の設定変更は、次に遅延を選ぶイベントから使う。確定済みの遅延は保持する。設定を下げた直後は、イベント順を保つために必要な間、新しい設定値を超える遅延を許容する。サンプルへの換算後も遅延の絶対上限は5 ms とする。
- イベントの時刻はホストが渡したブロック内のサンプル位置を基準とする。遅延後の時刻が次の処理ブロック以降になるイベントも、そのサンプル位置まで保持する。[Steinberg のイベント仕様](https://steinbergmedia.github.io/vst3_doc/vstinterfaces/structSteinberg_1_1Vst_1_1Event.html)

## 音源とエンベロープ

- **Sine** は基本波、**Pulse** は幅を調整できる矩形波とする。同じボイス内では両者が位相を共有する。
- **Noise** は Color が0でローパス、0.5で白色、1でハイパスになる。Raster 版では、係数 `0.08` の1次ローパスをサンプルごとに更新し、白色ノイズとローパス出力の差分をハイパス成分とする。Color に応じて白色ノイズと各成分を線形に混ぜる。白色ノイズ時に近い RMS になるよう、混ぜる成分間の相関を含めてゲインを補正する。
- 各音源に独立した Attack／Decay と Mix を適用して加算する。Raster 版を基準に、合計に固定ゲイン `0.2` と Output の線形ゲインを掛ける。
- Trigger は発音時のベロシティを目標値とし、その目標値を直後から Decay の時定数で指数減衰させる。出力振幅は Attack の時定数で目標値に追従する。Gate は開いている間に Attack で目標値に追従し、閉じると現在の振幅から Decay の時定数で指数減衰する。Attack が0 ms の場合、追従は即時とする。
- 発音中に Attack または Decay を変更した場合、各音源のエンベロープは現在の振幅を引き継ぎ、新しい値で処理を続ける。

### リトリガー

Raster 版の `_stipple_midi_voice.gendsp` と同じ挙動を継承する。Trigger の減衰中や Gate のリリース中に次の発音が始まるとき、各音源のアンプエンベロープはその時点の振幅から、次のノートのベロシティを目標に処理を続ける。Sine と Pulse の共通位相もその時点の値を引き継ぐ。DSP 状態の初期化時の位相は0、最初の発音までのノート番号は60とする。位相は休符やリリースを含め、処理中は毎サンプル進める。

## ピッチ

MIDI ノート番号69を440 Hz とする。Pitch、Detune、ピッチエンベロープを Sine と Pulse に共通で適用する。Pitch は0.01 st 刻みの線形操作とし、2 ms の時定数で平滑化する。Raster 版を基準に、両音源の発振周波数の上限はサンプルレートの0.49倍とする。

```text
frequencyHz = min(440 * 2 ^ ((note - 69 + smoothedPitchSt + pitchEnvSt) / 12
                             + detuneCents / 1200), sampleRate * 0.49)
```

- ピッチエンベロープは、Jitter 適用後の Trigger 発音開始時または Gate が開く時に開始する。Pitch Amount を初期変調量として、基準ピッチに向かって指数減衰する。Pitch Decay は初期変調量の1%に達するまでの時間とする。
- 発音中の Pitch Decay の変更は、現在のエンベロープ値から反映する。Pitch Env が Off の間もエンベロープは進行し、On に戻すと残量が反映される。Amount と On／Off の組み合わせで決まる変調の深さには、2 ms の時定数で平滑化をかける。

## パラメーターと UI

初版の操作子は20項目とする。範囲と初期値は Raster 版の開発パッチに合わせる。Mix、Width、Color、Output は表では無次元の値で示す。

| セクション | パラメーター | 範囲 | 初期値 |
| --- | --- | --- | --- |
| MIDI | Mode | Trigger / Gate | Trigger |
| SOUND | Sine Mix | 0〜1 | 0.85 |
| SOUND | Sine Attack | 0〜20 ms | 0.5 ms |
| SOUND | Sine Decay | 1〜500 ms | 18 ms |
| SOUND | Pulse Mix | 0〜1 | 0.20 |
| SOUND | Pulse Attack | 0〜20 ms | 0.5 ms |
| SOUND | Pulse Decay | 1〜500 ms | 18 ms |
| SOUND | Pulse Width | 0.02〜0.98 | 0.25 |
| SOUND | Noise Mix | 0〜1 | 0.12 |
| SOUND | Noise Attack | 0〜20 ms | 0.5 ms |
| SOUND | Noise Decay | 1〜500 ms | 18 ms |
| SOUND | Noise Color | 0〜1 | 0.75 |
| PITCH | Pitch | −24〜+24 st | 0 st |
| PITCH | Detune | −50〜+50 cents | 0 cents |
| PITCH | Pitch Env | Off / On | Off |
| PITCH | Pitch Amount | −48〜+48 st | +24 st |
| PITCH | Pitch Decay | 0.1〜500 ms | 10 ms |
| ERROR | Probability | 0〜100% | 100% |
| ERROR | Jitter | 0〜5 ms | 0 ms |
| OUT | Output | 0〜1 | 0.80 |

エディターは MIDI／SOUND／PITCH／ERROR／OUT の5区画に分け、Mode と数値を読み取れるようにする。SOUND の Decay は Gate 選択時に Release と表示し、同じ値とパラメーター ID を使う。Pitch は `st`、Detune は `cents`、時間は `ms` で表示する。

## ホスト連携と状態保存

| 処理 | 初版の精度 |
| --- | --- |
| Note On／Off の処理 | サンプル単位 |
| Jitter による発音タイミング | サンプル単位 |
| アンプ／ピッチエンベロープの更新 | サンプル単位 |
| ホストからのパラメーター変更の受け取り | CLAP はイベントのサンプル位置、VST3 はブロック単位 |

- 20項目をホストのオートメーション対象として公開し、公開後はパラメーター ID を維持する。CLAP では同一サンプル内もホストのイベント順で適用する。Mode と Pitch Env を除く18項目では、実単位の変調量を基本値に加え、範囲内に制限する。変調量は次の変更まで保持し、保存対象に含めない。VST3 のパラメーター変更は処理ブロックの冒頭で取り込み、同じパラメーターに複数の変更がある場合は最後の値を使う。そのブロック内の Probability の判定と新たな Jitter の選択には、取り込んだ値を使う。[JUCE のパラメーター変更処理](https://github.com/juce-framework/JUCE/blob/9.0.6/modules/juce_audio_plugin_client/juce_audio_plugin_client_VST3.cpp#L3615-L3659)
- パラメーター変更による不要なクリックを抑える箇所には DSP 内で平滑化を適用する。取り込んだパラメーター値を目標値とし、平滑化はサンプルごとに処理する。Pitch とピッチ変調の深さには、ピッチの節で定めた2 ms の時定数を使う。
- ホストのプロジェクトやプラグイン状態の保存と復元では、Mode を含む全パラメーター値を復元する。復元時には発音中のボイス、押鍵状態、保留イベントを初期化する。Max for Live 版から移行する場合は、ホストに移行先の形式を別インスタンスとして追加し、設定値を移す。[Steinberg の状態保存仕様](https://steinbergmedia.github.io/vst3_dev_portal/pages/FAQ/Persistence.html)
- DSP、ノート管理、乱数の状態はインスタンスごとに持つ。サンプルレートに応じて時間係数と Jitter のサンプル数を計算する。ホストが処理をリセットしたときは発音と保留イベントを消去し、設定値を維持する。

## 初版の受け入れ条件

- Bitwig Studio の CLAP ホストおよび VST3 ホストでインストゥルメントとして読み込める。ノート入力から発音し、左右に同じ信号が出る。
- Trigger の発音、Gate の短いノートと重なったノート、ID がない場合の同音の FIFO とチャンネルごとの対応、Probability 0%／100%、Gate の保持上限超過を確認する。
- `noteId` を使う構成では、異なるベロシティの同音ノートを重ね、後から押したノートを先に離すと、先に押したノートのベロシティへ戻ることを確認する。Probability や上限超過で見送ったノートの Note Off でも、発音中の別のノートが維持されることを確認する。
- Jitter 0 ms では通常時にサンプル位置どおりに発音し、設定変更時やブロック境界をまたぐ場合も、イベント順と Gate のノート長を維持する。複数のサンプルレートとブロックサイズで確認する。
- Trigger の減衰中と Gate のリリース中に再発音したとき、各音源のアンプエンベロープの振幅と Sine／Pulse の共通位相を継続する。発音中の Attack／Decay／Pitch の変更、Mode 切り替え、Pitch Env の開始条件と1%到達時間、Noise Color の RMS 補正を確認する。
- ホストで20項目をオートメーションでき、変更が各形式の時間精度で反映される。プロジェクトの再読み込みで値が復元され、複数インスタンスの押鍵や設定が互いに影響しない。

## 比較検証方法

- Bitwig Studio で CLAP 版を開き、Modulators の割り当てと解除、Gate の同音重複、Drum Machine での Choke、プロジェクト再読み込みを確認する。
- Apple Silicon Mac の Ableton Live 12 上で Max for Live 版と VST3 版に同じ MIDI クリップを送り、同じパラメーター値で比較する。単発のクリック、減衰中の高速連打、Gate のノートの重なりとリリースを対象とする。Pitch Env の範囲と初期値の試聴にもこの方法を使う。

## 実装時に決める項目

- 初版の対象 OS と配布方法。

## 移植元の確認資料

- Raster の `4a6735c` にある `SPEC.md`、`REWORK.md`、`README.md`。発音設計、操作子の構成、試聴で確認する項目の参照元とした。
- `Stipple_dev.amxd`、`_logic.maxpat`、`_stipple_midi.maxpat`、`_stipple_midi_event.gendsp`、`_stipple_midi_voice.gendsp`。操作子の数・初期値、シグナル経路、ノート処理、DSP の参照元とした。
- `test/logic_patch.test.js` と `test/stipple_midi.test.js`。パッチ配線、ノートの対応、Jitter のイベント順、ゲートの上限処理の参照元とした。
