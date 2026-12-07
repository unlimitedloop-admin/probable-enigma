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
  優先順位・チャンネル占有・割り込み・BGM復帰
  完了条件: ファミコン同様の発音制約を再現

- [ ] Phase 8: 再現性と負荷の検証
  FamiStudioとの聴き比べとDebugテストでのループ再生は確認済み。実ゲーム負荷でのバッファ枯渇や長時間再生を検証する。
  完了条件: 既存WAV方式から移行できる品質

- [ ] ポーズ・1フレーム送り時の音声同期
  PAUSEDに入ったら先行再生を停止し、フレーム送り1回につき進めたゲームフレーム分のBGM・SEだけを出力する。停止位置と再開時の連続性も検証する。現在、試聴テストが持つDxLibプレイヤーはゲームのポーズ通知を受けず、先行キューを再生する。ゲームのポーズ通知を受けるAudioManager経路にも、1フレーム分だけを出力する経路が必要。

- [ ] Phase 9: RetroEngineへの統合
  AudioManager・曲IDによるTXT再生・Debugメニューへの接続は確認済み。実ゲームのBGM・SE移行、設定UI、リソース管理、セーブ復元を進める。
  完了条件: 新サウンドエンジンを正式採用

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
- 旧WAV版と声部が変わる例がある。`rock_buster_bang` はSquare2とNoise、`enemy_small_explosion` は `Boom_SE` を使う場合はSquare2とNoiseを占有する。切り替え時に効果音の割り込みを確認する。
- TXTのワンショットとチャージ音はDebugのSoundPropertyで登録し、`PlaySe()` から再生できる。初期化時に声部別PCMを生成し、既存のSE優先度判定とDxLibのメモリサウンドを使う。チャージ音はTXTの `LoopPoint` をサンプル位置に変換し、DxLibで曲末からループさせる。`continuous` のTXT効果音には有効な `LoopPoint` が必要。TXT BGMはSEが占有する声部をPCM補充時にミュートし、演奏位置を進める。実ゲームのSoundProperty切り替えは今後の作業。
