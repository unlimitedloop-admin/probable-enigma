# Native NES APU — 矩形波のオフラインPoC

ゲームソリューションとは独立した C++20 のコンソールツール。FamiStudio TXT の最初の曲を読み、矩形波2チャンネルをそれぞれ 48 kHz / 16-bit / モノラルの PCM WAV に書き出す。既存の入力データは `mm2hack/assets/sounds/BGMs/walk_the_invisible_beta1.txt` にある。

## ゲーム内での発音テスト

`mm2hack` ディレクトリを作業ディレクトリにして、ゲームを引数 `debug` 付きで起動する。**Debug → Script → NES Pulse 1 Test** を選ぶと、A4・デューティ比25%の矩形波1chの再生を開始する。停止・再開は、入力デバイスがゲームパッドの場合は **X**、キーボードの場合は既定で **L** を押す。

**Debug → Script → FamiStudio Song Test** を選ぶと、`AudioManager::PlayBgm(L"walk_the_invisible")` がテスト用の `assets/_exams/audio/json/audio_config.json` に登録されたTXTを読み、楽曲のSquare1を再生する。停止後に再開すると曲頭から始まる。曲末ではTXTの `LoopPoint` に戻る。

両テストは 48 kHz / 16-bit / モノラルのPCMを生成し、DxLibのSoftSoundPlayerに再生中も補充する。楽曲テストではオフラインPoCと同じパーサー、演奏処理、発振器を使用する。APU BGMのセーブ復元とSEの排他制御は今後の実装範囲。

## 実行

Visual Studio の x64 Native Tools Command Prompt で、`RetroEngine.sln` のあるディレクトリから実行する。

```bat
set "APU_OUT=%TEMP%\RetroEngine-PulsePoc"
mkdir "%APU_OUT%"
cl /nologo /std:c++20 /EHsc /W4 /WX /O2 /Fo"%APU_OUT%\PulsePoc.obj" /Fe"%APU_OUT%\pulse-poc.exe" tools\native-nes-apu\PulsePoc.cpp
"%APU_OUT%\pulse-poc.exe" mm2hack\assets\sounds\BGMs\walk_the_invisible_beta1.txt "%APU_OUT%"
```

`Square1.wav` と `Square2.wav` は、全22パターン枠を再生した後、ゼロ始まりの枠2から最後までを再生する。`Square1.csv` と `Square2.csv` には、演奏フレームの開始サンプル、パターン枠、枠内フレーム、タイマー、音量、デューティ、アタックを記録する。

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

ビブラート、位相、フィルターは近似。エフェクトの進み方、音量段階、デューティ、ループ境界の波形は引き続き参照WAVとの照合が必要。三角波・ノイズ・DPCM、5chミックス、ゲーム内のリアルタイム出力は今後の実装範囲。
