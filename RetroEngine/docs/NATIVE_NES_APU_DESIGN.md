# 開発ロードマップ

- [ ] Phase 0: 既存プロジェクトの調査
  BgmManager・リソース管理・音量設定・初期化処理・Visual Studio構成の確認
  完了条件: 既存システムとの接続仕様を確定

- [ ] Phase 1: PCMストリーミングPoC
  DxLibとXAudio2の出力方式を検証。矩形波をリアルタイム生成
  完了条件: WAVを読み込まずに音が鳴る

- [ ] Phase 2: 仮想APUの実装
  Pulse1/2・Triangle・Noiseの波形生成、タイマー、ミキサー
  完了条件: 4chを単一ストリームで同期再生

- [ ] Phase 3: FamiStudio TXT Parser
  Project・Instrument・Envelope・Song・Pattern・Noteの解析
  完了条件: 添付TXTの全定義をエラーなく取得

- [ ] Phase 4: MusicSequencer
  演奏クロック・音符・音長・音量・パターン遷移・LoopPoint
  完了条件: 楽曲の音程とリズムを再現

- [ ] Phase 5: 音色とエフェクト
  Volume・Pitch・Arpeggio・Duty・Vibrato・Attack・FinePitch
  完了条件: FamiStudioの音色と演奏表現を再現

- [ ] Phase 6: DPCM音源
  16進数デコード・DPCM復号・サンプル割当・再生速度
  完了条件: 添付楽曲を全5chで演奏

- [ ] Phase 7: BGM・SFX排他制御
  優先順位・チャンネル占有・割り込み・BGM復帰
  完了条件: ファミコン同様の発音制約を再現

- [ ] Phase 8: 再現性と負荷の検証
  FamiStudio出力との比較・ループ・処理落ち・長時間再生
  完了条件: 既存WAV方式から移行できる品質

- [ ] Phase 9: RetroEngineへの統合
  BgmManager・設定UI・リソース管理・セーブ状態との接続
  完了条件: 新サウンドエンジンを正式採用
