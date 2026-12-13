# Native NES APU — ゲーム内再生とオフラインPoC

オフラインPoCは、FamiStudio TXTの最初の曲を読み、NES APUの5チャンネルを個別およびミックスで 48 kHz / 16-bit / モノラルのPCM WAVに書き出すC++20ツール。入力例は `mm2hack/assets/sounds/BGMs/walk_the_invisible_beta1.txt`。

## ゲーム内での発音テスト

`mm2hack` ディレクトリを作業ディレクトリにして、ゲームを引数 `debug` 付きで起動する。**Debug → Script → NES Pulse 1 Test** を選ぶと、A4・デューティ比25%の矩形波1chの再生を開始する。停止・再開は、入力デバイスがゲームパッドの場合は **X**、キーボードの場合は既定で **L** を押す。

**Debug → Script → FamiStudio Song Test** を選ぶと、`AudioManager::PlayBgm(L"walk_the_invisible")` がテスト用の `assets/_exams/audio/json/audio_config.json` に登録されたTXTを読み、Square1・Square2・Triangle・Noise・DPCMを同期再生する。停止後に再開すると曲頭から始まり、曲末では全声がTXTの `LoopPoint` に戻る。

**Debug → Script → FamiStudio Test - Wily Stage 1** では、`assets/sounds/BGMs/R3_dr_wily_stage_1.txt` を使って矩形波2声・三角波・ノイズを再生する。末尾のパターンは `PatternCustomSettings` に従って104フレーム再生し、その後2番目のパターン枠へ戻る。

矩形波2声と、三角波・ノイズ・DPCMの3声にそれぞれNES DACの非線形特性を適用し、1本のPCMに変換する。DPCMはTXTに埋め込まれたサンプルの16進データとキー割り当てを使う。 [NESdevのミキサー仕様](https://www.nesdev.org/wiki/APU_Mixer)

両テストは 48 kHz / 16-bit / モノラルのPCMを生成し、DxLibのSoftSoundPlayerに再生中も補充する。楽曲テストではオフラインPoCと同じパーサー、演奏処理、発振器を使用する。APU BGMのセーブ復元とSEの排他制御は今後の実装範囲。

**Debug → Script → APU Voice Priority Test** では、約3.3秒ごとに同じ割り込みを再現する。SQ1の低音は鳴り続け、SQ2はフレーム88〜119でSEに切り替わる。SE終了後の120〜127はSQ2が無音になり、128のBGM音符で復帰する。124の音量指定だけの行では復帰しない。入力の **X**（既定のキーボードでは **L**）で停止・再開する。

## 実行

**Debug → Script → FamiStudio SFX Test** で **A** を押すとPlink（SQ2）、**B** を押すとHit（SQ2＋Noise）が鳴る。**X** でチャージ音（SQ2）のループを開始・停止できる。優先度はチャージ音とHitが2、Plinkが1。FamiStudioの曲テストではA・BでBGMとSEの競合を確認できる。TXTの効果音は初期化時に声部別PCMへ変換し、`PlaySe()` がDxLibのメモリサウンドで再生する。

Visual Studio の x64 Native Tools Command Prompt で、`RetroEngine.sln` のあるディレクトリから実行する。

```bat
set "APU_OUT=%TEMP%\RetroEngine-PulsePoc"
mkdir "%APU_OUT%"
cl /nologo /std:c++20 /EHsc /W4 /WX /O2 /Fo"%APU_OUT%\PulsePoc.obj" /Fe"%APU_OUT%\pulse-poc.exe" tools\native-nes-apu\PulsePoc.cpp
"%APU_OUT%\pulse-poc.exe" mm2hack\assets\sounds\BGMs\walk_the_invisible_beta1.txt "%APU_OUT%"
```

`Mix.wav` と声部別の `Square1.wav`、`Square2.wav`、`Triangle.wav`、`Noise.wav`、`DPCM.wav` を出力する。全22パターン枠を再生した後、ゼロ始まりの枠2から最後までを再生する。各声のCSVでフレームとサンプルの対応、パターン枠、枠内位置、発音イベントを確認できる。

FamiStudio 4.5.3 のCLIで同じ条件の参照WAVを作成できる。インストール先に合わせて実行ファイルのパスを指定する。 [FamiStudio CLI ドキュメント](https://famistudio.org/doc/cmdline/)

```bat
set "FAMISTUDIO=C:\Program Files\FamiStudio\FamiStudio.exe"
set "SONG=mm2hack\assets\sounds\BGMs\walk_the_invisible_beta1.txt"
"%FAMISTUDIO%" "%SONG%" wav-export "%APU_OUT%\reference-square1.wav" -wav-export-rate:48000 -wav-export-loop:2 -wav-export-channels:1
"%FAMISTUDIO%" "%SONG%" wav-export "%APU_OUT%\reference-square2.wav" -wav-export-rate:48000 -wav-export-loop:2 -wav-export-channels:2
```

## 実曲での初回比較

| 指標 | Square1 C++ / FamiStudio | Square2 C++ / FamiStudio |
| --- | ---: | ---: |
| 最初に PCM の絶対値が128を超えた位置（サンプル） | 31,967 / 31,959 | 31,971 / 31,967 |
| 冒頭音の周波数（Hz、正方向ゼロ交差で概算） | 329.95 / 329.95 | 261.31 / 261.40 |
| WAV全体のサンプル数 | 5,367,191 / 5,367,160 | 5,367,191 / 5,367,160 |

CSVでは、演奏フレーム3,520で枠21から枠2に戻る。各フレーム開始から280〜519サンプルの範囲で参照WAVのピークを調べると、C++側が無音と判定した区間のうち、絶対値128を超えたフレームはSquare1で15、Square2で77あった。この閾値比較には波形の減衰やフレーム境界の微差も含まれる。

## 現在の範囲

固定グルーヴのNTSC曲を対象とする。矩形波は NES のタイマーと8ステップのデューティ列を使い、フレーム単位で音符、音量・ピッチエンベロープ、FinePitch、デューティ指定を反映する。 [NESdev の矩形波仕様](https://www.nesdev.org/wiki/APU_Pulse)

ビブラートはFamiStudio 4.5.3の速度・深さテーブルに従う。FamiStudioテンポでは、音量エンベロープのリリースと音符の長さに基づくスライドも再現する。検証用TXTは `assets/_exams/audio/nes_apu_vibrato.txt` と `assets/_exams/audio/nes_apu_effects.txt`。 [FamiStudioのビブラート実装](https://github.com/BleuBleu/FamiStudio/blob/4.5.3/FamiStudio/Source/Project/Envelope.cs)

位相、フィルターとサンプリングは近似。DPCMは埋め込みサンプルと今回の楽曲で使うマッピングに対応し、アタック時の初期DAC値は64とする。
