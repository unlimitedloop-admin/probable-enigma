# 開発ロードマップ

- [x] Phase 0: 既存プロジェクトの調査
  BgmManager・リソース管理・音量設定・初期化処理・Visual Studio構成の確認
  完了条件: 既存システムとの接続仕様を確定

- [x] Phase 1: PCMストリーミングPoC
  生成した48 kHz / 16-bit / モノラルPCMをDxLibのSoftSoundPlayerでリアルタイムに出力。Windows上のゲームで動作を確認。

- [x] Phase 2: 仮想APUの実装
  Pulse1/2・Triangle・Noiseを1本のPCMストリームで同期再生。4声曲とDPCMを含む5声曲で出力を確認。

- [x] Phase 3: FamiStudio TXT Parser
  今回の検証曲に必要なProject・Instrument・Envelope・Song・Pattern・Noteを取得。固定グルーヴのFamiStudioテンポとパターン枠ごとの長さ変更に対応。

- [x] Phase 4: MusicSequencer
  演奏クロック・音符・音長・音量・パターン遷移・LoopPointを実装。5声の同期と、終端のカスタムパターンを含む曲のループを確認。

- [x] Phase 5: 音色とエフェクト（今回の検証範囲）
  Volume・Pitch・Arpeggio・Duty・Vibrato・Attack・FinePitchを実装。ビブラートの速度・深さ・解除、音量エンベロープのリリース、上下スライドを短音の参照WAVと比較。FamiStudioテンポでは発音位置と音長でディレイとカットを表現し、再生を確認。

- [x] Phase 6: DPCM音源
  TXTの `DPCMSample.Data` と `DPCMMapping` からサンプル、割り当て、再生速度を取得し、全5声を出力。DPCMの再トリガーを含む楽曲をゲーム内で確認。埋め込みデータを持つ今回の楽曲はTXT単体で再生できる。

- [x] Phase 7: BGM・SFX排他制御
  - [x] 優先度によるチャンネルの一括確保と割り込みを実装。複数チャンネルのSEで読み込みに失敗した場合は、再生中のSEと占有状態を維持する。
  - [x] SEが占有するBGMチャンネルを消音しながら演奏位置を進める。SE終了後、音量だけの変更では復帰せず、次の発音で復帰することをPCMのサンプル比較で確認済み。SEに割り込まれた声部以外は再生を継続する。
  - [x] Demo Stage 2の実プレイで、SEが重なる場面やBGM復帰に聴感上の違和感がないことを確認済み。

- [x] Phase 8: 再現性と負荷の検証
  - [x] 標準APUの5声、主要エフェクト、BGMのループをDebugで試聴済み。
  - [x] Demo Stage 2を約10分間試遊し、ループの継ぎ目、SEの重なり、画面切り替えで音切れがないことを確認済み。
  - [x] DxLibバックエンドテストで、BGM・マスター音量、再生中のSE音量と消音、シーン終了時に使う音声解放とメニュー音の再生を確認済み。
  - [x] `--apu-load-check` で、Demo Stage 2のBGMと複数のSEを約12秒間再生し、更新直前のPCM残量を測定。描画なしの検証では残量0の観測はなかった。
  - [x] Demo Stage 2の実プレイで、射撃・被弾・敵撃破を含む30秒間のPCM残量を測定。補充前の1,800回の観測で最小2,854サンプル（約59.5 ms）、残量0と補充エラーはいずれも0回。うちSEがチャンネルを占有した449回の最小残量は2,861サンプル（約59.6 ms）。
  - [x] Demo Stage 2でサウンド設定を変更し、BGM音量0で射撃音だけが聞こえ、SE音量0でSEが消音されることを実機で確認。SE音量0でも、SEによるBGMチャンネルの割り込みは発生する。
  - [x] SOUND TEST MODEでBGMを再生中にBACKでBackdoor Menuへ戻り、切り替えと同時に曲が止まり、残音やクリック音が聞こえないことを実機で確認。

- [ ] ポーズ・1フレーム送り時の音声同期
  PAUSEDに入ったら先行再生を停止し、フレーム送り1回につき進めたゲームフレーム分のBGM・SEだけを出力する。停止位置と再開時の連続性をフレーム数HUDで確認する。AudioManagerには通常の一時停止と再開がある。フレーム送りに合わせて1フレーム分だけ出力する経路は未実装。

- [ ] Phase 9: RetroEngineへの統合
  - [x] AudioManagerからIDでTXTのBGM・SEを再生し、Debugメニューで確認済み。SEの発音チャンネルとJSONの設定を初期化時に照合する。
  - [x] TXTチャージ音のループをDebugで試聴済み。DxLibを使うテストで、ループ後の再生位置と一時停止状態の復元・再開を確認済み。保存位置がPCMの範囲外なら再生状態を変更する前に拒否する。
  - [x] Demo Stage 2のSEを12件、既存IDでTXTへ切り替え。発音チャンネルと優先度を照合し、実ゲームで試聴済み。
  - [x] Demo Stage 2のBGMを既存IDのままTXTへ切り替え、実ゲームで再生とセーブ復元を確認済み。現在の曲は `Rockman_7_walk_the_invisible.txt` で、差し替え後の発音も確認済み。TXT BGMは曲ID、未再生のPCMを差し引いたサンプル位置、一時停止とフェードの状態を保存する。
  - [x] Backdoor Menuの `enter_ring` と `plink_ring` を既存IDのままTXTへ切り替え、実ゲームで試聴済み。
  - [x] ゲーム用・テスト用WAVと専用の設定・再生経路を撤去。バックエンドテストはTXTで実行する。旧セーブのBGM位置をTXTへ換算する処理は維持する。
  - [x] Backdoor MenuのSOUND TEST MODEで、BGM・SFXの番号選択、個別の再生・停止、波形表示を確認済み。

## 次の作業順

1. **ポーズ・1フレーム送りの音声同期を実装する。** BGMとSEの出力をゲームフレームに合わせ、停止・フレーム送り・再開の順で確認する。

旧WAV版のBGM状態からTXTへの換算は自動テスト済みで、実際の旧セーブファイルは未確認。ループ後の復元でPCM波形が異なる件は、聴感上の症状が確認された場合に再調査する。

音量設定UIの声部別オン・オフは別途実装する。ステージ演出による一時ミュートと併用できるようにする。

拡張音源は標準APUの統合後に、VRC6、N163の順で進める。

### PCM残量の計測

Debug x64版を `mm2hack` を作業ディレクトリにして `--apu-load-check` 付きで起動する。通常は約16 ms、一定間隔で約35 ms待ってから更新し、BGMの補充直前にDxLibの未再生PCMを観測する。結果は作業ディレクトリの `apu-load-check.txt` に出力する。終了コード0は再生中に残量0を観測しなかったことを示す。

実ゲームを計測するには、`mm2hack.env` に `$MM2HACK_APU_TRACE true` を追加して起動する。作業ディレクトリの `apu-game-trace.csv` に、BGM補充時点の未再生PCM、SE要求、音量変更、音源解放を記録する。ログは計測を有効にして起動するたびに上書きする。

`refill` 行の `pending_samples` は補充直前にDxLibが保持している未再生サンプル数。48 kHzのため48サンプルが1 msに相当する。残量0と `queue_error` の有無を、BGM再生中の場面ごとに確認する。`volume` 行にはマスター・BGM・SE音量と出力の有効状態を、`release` 行には解放後のBGMとSEの状態を記録する。実際の出力に残音がないかは聴取または録音でも確認する。

## 出力方式

PCM出力はDxLibを継続する。現状のDebugテストで標準APUの5声を再生できており、拡張音源も同じPCMストリームに合成する。XAudio2は、実ゲーム負荷でバッファ枯渇や遅延の問題が再現し、DxLibのバッファ調整で解消できない場合に再評価する。

## 拡張音源

- [ ] Konami VRC6。矩形波2声とノコギリ波1声を標準APUと同期して再生する。
- [ ] Namcot 106/163。FamiStudioのN163として、波形データと使用チャンネル数を読み込み、複数の波形チャンネルを標準APUと同期して再生する。

Sunsoft FME-7（FamiStudioのSunsoft S5B）は対応範囲外。 [FamiStudioの拡張音源仕様](https://famistudio.org/doc/expansion/)

## SoundPropertyのTXT移行案

`DemoStage2SoundProperty.json` と `BackdoorMenuSoundProperty.json` の既存IDを使う。BGMとSEは共通の `source`、`file`、`song` で楽曲を指定する。`file` はゲームの作業ディレクトリからの相対パス、`song` はTXT内の `Song Name` と一致させる。以下は移行後の記述例。

```json
{
  "bgm": {
    "demo_stage_2_bgm": {
      "source": "famistudio_txt",
      "file": "assets/sounds/BGMs/Rockman_7_walk_the_invisible.txt",
      "song": "Rockman 7 - walk the invisible"
    }
  },
  "se": {
    "landing_thump": {
      "source": "famistudio_txt",
      "file": "assets/sounds/SoundEffects/Landing_SE.txt",
      "song": "LandingSE",
      "channels": [
        { "voice": "pulse2", "priority": 0 }
      ]
    },
    "rock_buster_charge": {
      "source": "famistudio_txt",
      "file": "assets/sounds/SoundEffects/ExBusterCharge_SE.txt",
      "song": "ExBusterCharge",
      "channels": [
        { "voice": "pulse2", "priority": 2 }
      ],
      "restore_policy": "continuous"
    }
  }
}
```

- 音色・発音する声部・ループ位置はTXTから取得する。空のパターンを配置している声部は占有しない。SEで使用する声部はまとめて確保し、BGMは割り込み中も演奏位置を進める。SE終了後、割り込まれたBGM声部は次の `Value="音階"` のフレームで復帰する。音量やピッチだけの行では復帰しない。ほかの声部は通常どおり演奏する。
- SEの優先度は既存形式の `se.<id>.channels[].priority` を維持する。各要素の `voice` はTXTの発音チャンネルに対応させ、0（低）・1（通常）・2（高）を設定できる。TXT版の `file` と `song` は効果音IDの直下で指定する。
- `LoopPoint=-1` はワンショットとし、曲末で終了する。`restore_policy` の既定は `transient`。チャージ音はTXTのループと `continuous` を組み合わせ、セーブ復元の対象にする。
- TXT音源のループ位置はFamiStudioで編集してTXTに書き出す。JSONの `loop_start` と `loop_end` は受け付けない。
- `plink_ring` の移行先は `assets/sounds/SoundEffects/Plink_SE.txt` の `Plink_SE`。TXTはSquare2で発音する。Debugの旧オーディオテストと専用のサンプルWAVは撤去済み。
- `rock_buster_bang` の発音はSquare2。TXT内の無音のNoiseは占有しない。`enemy_small_explosion` は `Boom_SE` のSquare2とNoiseを占有する。切り替え時に効果音の割り込みを確認する。
- TXTのワンショットとチャージ音はDebugとDemo Stage 2のSoundPropertyで登録し、`PlaySe()` から再生できる。初期化時に声部別PCMを生成し、既存のSE優先度判定とDxLibのメモリサウンドを使う。チャージ音はTXTの `LoopPoint` をサンプル位置に変換し、DxLibで曲末からループさせる。`continuous` のTXT効果音には有効な `LoopPoint` が必要。Demo Stage 2のTXT BGMはSEの終了後、対象チャンネルの次の発音で復帰する。
