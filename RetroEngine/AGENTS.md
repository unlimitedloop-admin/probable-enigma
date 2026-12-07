# RetroEngine のファイル形式

- ソースファイルは UTF-8（BOMなし）、改行は LF で保存する。
- FamiStudio のエクスポートなど、データとして扱う `.txt` は LF と CRLF のどちらも使用できる。既存ファイルや外部ツールの出力を改行コードだけのために変換しない。

## コミットメッセージ

新しいコミットでは、件名または本文の末尾に空行を置いてから、次のトレーラーを追加する。

```text
Co-authored-by: Codex <noreply@openai.com>
```
