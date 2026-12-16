# 難易度設定と敵定義 JSON の拡張案

2026-12-16 作成 · 設計提案 · 対象は RetroEngine / mm2hack

ゲーム開始時に難易度を決め、プレイ中は固定する。敵の能力と行動は現在の定義を
DEFAULT として、選択した難易度の差分だけを重ねる。敵の色は配置側が
`"palette": "auto"` を指定したときだけ難易度に連動させる。

この文書の **合意事項** は目標とする動作を示す。**実装案** のキー名、数値、
検証方法は変更可能であり、現行ローダーはまだ難易度別の差分を適用しない。

## 1. ゲーム開始と復帰（合意事項）

| 入口 | 難易度の決め方 |
|---|---|
| NEW GAME | DEFAULT / EASY / HARD / HYPER から選択する |
| PASSWORD | パスワードに記録された難易度で再開する。再選択は行わない |
| デバッグ用 BackdoorMenu | ステージに入る前に任意の難易度を選べる |
| 実行状態のロード | 保存時の難易度と対応する敵定義を復元する |

ミス後の再開、ステージ移動、コンティニューでは同じ難易度を維持する。
デバッグで別の難易度を試すときはメニューに戻って入り直す。

### 内部表現の実装案

| 表示名 | JSON の識別子 | 保存値案 |
|---|---|---|
| DEFAULT | `default` | 0 |
| EASY | `easy` | 1 |
| HARD | `hard` | 2 |
| HYPER | `hyper` | 3 |

共通の `DifficultyMode` を用意し、開始時に確定した値をゲームセッションが保持する。
保存値は識別用で、難しさの順序や倍率の計算には使わない。4種類は2ビットで
表現できる。パスワードの入力方式（6×6のボール配置や文字入力）、符号化、
誤入力検出は別途設計する。

## 2. 敵定義の基本方針（合意事項）

- 敵ごとに1つの JSON を維持する。既存の `abilities`、`initial_state`、
  `states` が DEFAULT の動作を決める。
- EASY、HARD、HYPER はそれぞれ DEFAULT から直接派生する。
  HYPER に HARD の設定は自動継承させない。
- 差分のない敵や項目には基本値を使う。既存の敵を一括で書き換える必要はない。
- HP、攻撃力、索敵範囲、弾速、連射数、待機時間に加え、攻撃順や分岐も変更できるようにする。
- 色の指定は能力や行動に影響しない。例えば EASY で `hard` 色を選んだ敵も EASY の動作をする。

## 3. TATEBO の記述例（実装案）

[TATEBO.json](../mm2hack/assets/data/enemies/TATEBO.json) のルートに
`difficulty_presets` を追加する。以下は追加部分のみで、バランス調整用の仮値。
DEFAULT 用の差分は作らない。

```json
{
    "difficulty_presets": [
        {
            "id": "easy",
            "palette": "easy",
            "abilities": { "hp": "0x03", "projectile_power": "0x01" },
            "states": {
                "burst": {
                    "burst": { "count": 3, "interval_frames": 10, "speed_px_per_frame": 3.0 }
                }
            }
        },
        {
            "id": "hard",
            "palette": "hard",
            "abilities": { "hp": "0x07" },
            "states": {
                "burst": {
                    "burst": { "count": 7, "interval_frames": 5 }
                }
            }
        },
        {
            "id": "hyper",
            "palette": "hyper",
            "states": {
                "burst": {
                    "burst": { "count": 9, "interval_frames": 4 }
                }
            }
        }
    ]
}
```

外側の `burst` はステートID、内側の `burst` はそのステートの連射設定。
EASY の例では水平弾が3発になり、発射音なしの設定は残る。放物線弾は個別に
`power` を持つので、共通の `projectile_power` を変更しても威力3のままになる。
HYPER の HP は省略されているので DEFAULT の5を使う。

### 攻撃周期を調整するとき

作成時の設定では、初回索敵の `idle` と再索敵の `cooldown` はともに
水平104px、垂直160px。両方の範囲を変える場合は両ステートを調整する。

| 区間 | DEFAULT のフレーム数 |
|---|---:|
| 放物線弾から盾を上げるまで | 45 |
| 盾を上げてから水平弾の初弾まで | 27 + 3 |
| 水平弾の初弾から最終弾まで | (5 − 1) × 6 |
| 最終弾から盾を戻すまで | 12 |
| 再索敵までの最短待機 | 103 |
| 再索敵から放物線弾まで | 3 |
| **最短攻撃周期** | **217F** |

連射数を増やすと盾を上げている時間も変わる。難易度を調整するときは、
プレイヤーが反撃できる時間と、配置場所で水平弾を避けられるかも確認する。

## 4. 差分の合成規則（実装案）

1. 基本の敵定義をコピーし、選択中のプリセットを1つだけ適用する。
2. オブジェクトはキー単位で再帰的に合成する。省略した値は維持し、
   `false` と `0` は明示指定として扱う。削除を意味する `null` は受け付けない。
3. 基本定義の `states` は既存の配列形式を維持する。差分側だけはステートIDを
   キーにしたオブジェクトにする。既存ステートの配列順は変えない。
4. `frames`、`transitions`、`projectile_spawns` などの配列は、指定された場合に
   配列全体を置換する。配列位置で部分上書きしない。
5. 合成後に既存のローダーで型、数値範囲、初期ステート、遷移先、連射設定を検証する。
   未知の難易度、重複ID、存在しないステートへの上書きはエラーにする。
   診断には敵ID、難易度、該当キーを含める。

### 行動を変更する例

EASY で放物線弾を省略する場合は、初回とクールダウン後の両方から
`raise` へ進める。以下は EASY プリセット内に記述する断片。

```json
{
    "states": {
        "idle": {
            "transitions": [
                { "when": "player_near", "x": 104, "y": 160, "to": "raise" }
            ]
        },
        "cooldown": {
            "transitions": [
                { "when": "player_near", "min_frames": 103, "x": 104, "y": 160, "to": "raise" }
            ]
        }
    }
}
```

[METALL.json](../mm2hack/assets/data/enemies/METALL.json) のように偶数・奇数で
分岐する場合は、維持する分岐と共有カウンターの更新指定も置換後の配列に含める。
将来は専用の `add_states` 配列で新しい行動を追加し、遷移や発射弾の個別編集が
必要になったら任意のIDによる照合を検討する。

## 5. マップエディタと色の優先順位

**合意事項**　配置の `properties.palette` が `auto` のときだけ難易度に連動する。
それ以外は配置で指定された色を維持する。既存の `custom` 配置もそのまま残す。

```json
{
    "type": "enemy",
    "id": "tatebo_example",
    "roomId": 0,
    "position": { "x": 224, "y": 193 },
    "properties": { "kind": "tatebo", "palette": "auto" }
}
```

上記のプリセット例での解決結果は次のとおり。

| 配置の指定 | DEFAULT | EASY | HARD | HYPER |
|---|---|---|---|---|
| `auto` | default | easy | hard | hyper |
| `default` または省略 | default | default | default | default |
| `custom` | custom | custom | custom | custom |
| `easy` | easy | easy | easy | easy |

**実装案**　`auto` は配置用の予約語とする。エディタの選択肢には
`palette_presets` の各IDに加えて `auto` を表示し、保存時も文字列のまま残す。
難易度別の `palette` が未指定なら `default`、存在しない色名を参照した場合は
警告を出して `default` を使う。パレット名と難易度名の一致は必須にしない。

## 6. 読み込みとセーブ復元（実装案）

| 担当 | 処理 |
|---|---|
| ゲーム開始処理・BackdoorMenu | 開始前に難易度を確定し、セッションに渡す |
| [PlayerSession](../mm2hack/src/apps/world/session/PlayerSession.h) | 難易度を保持する。残機の初期化で選択値を失わないようにする |
| [EnemyDefinitionLoader](../mm2hack/src/apps/world/entity/enemy/animation/EnemyDefinitionLoader.cpp) | JSON の基本定義と選択した差分を合成・検証する |
| [EnemyDefinitionCatalog](../mm2hack/src/apps/world/entity/enemy/animation/EnemyDefinitionCatalog.cpp) | ステージ用の合成済み定義を保持する。別難易度の開始時は再構築する |
| [EnemySpawnDirector](../mm2hack/src/apps/scenes/phases/EnemySpawnDirector.cpp) | 配置ごとに基本色を解決し、対応する画像と敵定義を渡す |
| EnemyEntity / AnimationStatePlayer | 合成済みの定義を従来どおり実行する |

[実行状態のセーブ](SAVE_STATE_DESIGN.md) には難易度も記録する。
復元時は保存された難易度を先に読み、対応する敵定義とパレットを用意してから、
敵のステート番号、経過フレーム、パレット番号を検証・復元する。
復元に失敗した場合はプレイ中の状態を維持する。旧形式の扱いは保存形式の
更新時に決める。定義の並びが変わった場合の互換性にも注意する。

## 7. 導入手順と確認項目

1. 難易度の共通型とセッションへの受け渡しを追加し、BackdoorMenu で4モードを起動する。
2. JSON の差分合成を追加し、差分なしの METALL と DEFAULT の TATEBO が従来どおり動くことを確認する。
3. 同じ部屋に `auto` と `custom` の TATEBO を置き、全モードで行動と色を別々に確認する。
4. HARD の連射途中で保存し、別モードの起動後に復元する。難易度、色、残りの弾数と発射時刻を照合する。
5. 不正な遷移先や重複IDを検出できること、未指定の能力値や反射設定が維持されることをテストする。

## 8. 将来の検討事項

- **暗転・点滅**　生成時に確定した基本色を保持し、描画時に環境演出を重ねる。
  復色時には各個体の基本色に戻す。発光部や敵弾の扱い、既存フェードとの適用順は別途検討する。
- **難易度別の出現制御**　配置側の `difficulty_modes` で敵やアイテムの出現を制御する案。
  省略時は全モードで出現させる。回避空間の少ない場所での配置調整に使える。
- **パスワード**　進行状況と難易度を合わせて復元する。入力画面とデータ形式は別文書で設計する。
