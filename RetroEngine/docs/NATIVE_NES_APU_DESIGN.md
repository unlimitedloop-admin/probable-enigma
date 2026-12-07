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

- [ ] Phase 7: BGM・SFX排他制御
  - [x] 優先度によるチャンネルの一括確保と割り込みを実装。複数チャンネルのSEで読み込みに失敗した場合は、再生中のSEと占有状態を維持する。
  - [x] SEが占有するBGMチャンネルを消音し、演奏位置を進める。SE終了後は次の発音まで消音を維持することをDebugで確認済み。
  - [ ] 実ゲームで、チャージ音・射撃・着地・被弾などが重なったときの優先度、占有チャンネル、次の発音でのBGM復帰を確認する。先行生成済みのBGM PCMによる割り込み直後の音の重なりも確認する。

- [ ] Phase 8: 再現性と負荷の検証
  - [x] 標準APUの5声、主要エフェクト、BGMのループをDebugで試聴済み。
  - [ ] 実ゲームの負荷で長時間再生し、PCMのバッファ枯渇、音切れ、場面切り替え後の残音を確認する。BGMとSEの音量設定も切り替え前後で確認する。

- [ ] ポーズ・1フレーム送り時の音声同期
  PAUSEDに入ったら先行再生を停止し、フレーム送り1回につき進めたゲームフレーム分のBGM・SEだけを出力する。停止位置と再開時の連続性をフレーム数HUDで確認する。AudioManagerには通常の一時停止と再開がある。フレーム送りに合わせて1フレーム分だけ出力する経路は未実装。

- [ ] Phase 9: RetroEngineへの統合
  - [x] AudioManagerからIDでTXTのBGM・SEを再生し、Debugメニューで確認済み。SEの発音チャンネルとJSONの設定を初期化時に照合する。
  - [x] TXTチャージ音のループをDebugで試聴済み。DxLibを使うテストで、ループ後の再生位置と一時停止状態の復元・再開を確認済み。保存位置がPCMの範囲外なら再生状態を変更する前に拒否する。
  - [x] Demo Stage 2のSEを12件、既存IDでTXTへ切り替え。発音チャンネルと優先度を照合し、実ゲームで試聴済み。
  - [x] Demo Stage 2のBGMを既存IDのまま `R3_dr_wily_stage_1.txt` に切り替え。TXT BGMは曲ID、未再生のPCMを差し引いたサンプル位置、一時停止とフェードの状態を保存する。復元時は曲頭から保存位置までシーケンサーを進めてからPCMを出力する。
  - [ ] Backdoor MenuのSEをTXTへ切り替える。Demo Stage 2のBGMを実ゲームで試聴し、画面遷移とセーブのロードを確認する。
  - [ ] 参照切れがないことを確認したうえで、ゲームリソースからWAVを除外し、WAV専用の設定と再生経路を削除する。

## 次の作業順

1. **Demo Stage 2の移行を実ゲームで確認する。** BGMのループ、SE割り込み、画面遷移、新旧セーブのロードを確認する。旧WAVのBGMは保存された最初のAPUチャンネルの時刻をTXTの再生位置に換算する。WAVとTXTでループ位置が異なるため、旧セーブでの楽曲上の位置は近似になる。
2. **Backdoor MenuのSEを移行する。** メニューの入場音・決定音などを確認する。
3. **実ゲームで排他制御と負荷を検証し、WAVを撤去する。** Phase 7・8の残項目を検証し、SoundPropertyと配布リソースにWAVの参照がなくなった段階で、WAV専用コードと設定を削除する。
4. **ポーズ・1フレーム送りの音声同期を実装する。** BGMとSEの出力をゲームフレームに合わせ、停止・フレーム送り・再開の順で確認する。

拡張音源は標準APUの統合後に、VRC6、N163の順で進める。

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
      "file": "assets/sounds/BGMs/R3_dr_wily_stage_1.txt",
      "song": "Rockman 3 - Dr. Wily Stage 1"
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
- TXT音源のループ位置はFamiStudioで編集してTXTに書き出す。TXT音源のJSONでは `loop_start` と `loop_end` を指定できない。WAVからの移行が完了したら、WAV用のループ区間の読み込みと適用を削除する。
- `plink_ring` の移行先は `assets/sounds/SoundEffects/Plink_SE.txt` の `Plink_SE`。TXTはSquare2で発音する。Debugの旧オーディオテストと専用のサンプルWAVは撤去済み。
- `rock_buster_bang` の発音はSquare2。TXT内の無音のNoiseは占有しない。`enemy_small_explosion` は `Boom_SE` のSquare2とNoiseを占有する。切り替え時に効果音の割り込みを確認する。
- TXTのワンショットとチャージ音はDebugとDemo Stage 2のSoundPropertyで登録し、`PlaySe()` から再生できる。初期化時に声部別PCMを生成し、既存のSE優先度判定とDxLibのメモリサウンドを使う。チャージ音はTXTの `LoopPoint` をサンプル位置に変換し、DxLibで曲末からループさせる。`continuous` のTXT効果音には有効な `LoopPoint` が必要。Demo Stage 2のTXT BGMはSEの終了後、対象チャンネルの次の発音で復帰する。
