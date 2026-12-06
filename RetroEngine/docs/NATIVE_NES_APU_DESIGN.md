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

- [ ] Phase 9: RetroEngineへの統合
  AudioManager・曲IDによるTXT再生・Debugメニューへの接続は確認済み。実ゲームのBGM・SE移行、設定UI、リソース管理、セーブ復元を進める。
  完了条件: 新サウンドエンジンを正式採用

## 出力方式

PCM出力はDxLibを継続する。現状のDebugテストで標準APUの5声を再生できており、拡張音源も同じPCMストリームに合成する。XAudio2は、実ゲーム負荷でバッファ枯渇や遅延の問題が再現し、DxLibのバッファ調整で解消できない場合に再評価する。

## 拡張音源

- [ ] Konami VRC6。矩形波2声とノコギリ波1声を標準APUと同期して再生する。
- [ ] Namcot 106/163。FamiStudioのN163として、波形データと使用チャンネル数を読み込み、複数の波形チャンネルを標準APUと同期して再生する。

Sunsoft FME-7（FamiStudioのSunsoft S5B）は対応範囲外。 [FamiStudioの拡張音源仕様](https://famistudio.org/doc/expansion/)
