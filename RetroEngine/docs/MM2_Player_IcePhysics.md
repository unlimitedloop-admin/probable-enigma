# ロックマン2 プレイヤー横移動・氷の床（滑り）解析メモ

> C++20（RetroEngine）移植用の解析ドキュメント
> 対象: ロックマン2（NES） / 解析環境: FCEUX 2.6.6 デバッガー / 該当バンク: `0E`（一部 `0F`）

---

## 1. 概要

- プレイヤーの横移動速度は、**状態番号 `$2C` で引く速度テーブル**の値がそのまま毎フレームセットされる。
- 氷の床では、これに加えて **慣性速度 `$3F:$3E`** が記録される。キーを離したり反転したりすると、慣性が少しずつ減速しながら速度を上書きする。これが「滑り」の正体。
- 氷かどうかは、**足元2点のタイル属性**から決まる **床モード `$40`** の bit7 で判定する（属性 `7` が氷）。
- **座標の移動方向とスクロール方向は、向きフラグ（`$0420` bit6）ではなく `$42` で決まる**。減速中は `$42` が更新されないため、反転したりノックバックを受けたりしても、慣性が消えるまでは `$42` の向きに滑り続ける。
- 加速側には慣性がない（歩き出しはテーブルの値に即座になる）。**減速側だけに慣性がかかる**作り。
- 速度値はすべて **8.8 固定小数点**（上位 = 整数ピクセル、下位 = 1/256 ピクセル）。

---

## 2. RAM マップ

| アドレス | 内容 | 確度 | 備考 |
|---|---|---|---|
| `$0600` | プレイヤー X速度（上位・整数） | 確定 | オブジェクト配列（$20刻み）のスロット0 |
| `$0620` | プレイヤー X速度（下位・1/256） | 確定 | 同上 |
| `$0640` / `$0660` | Y速度（上位 / 下位） | 推定 | 他オブジェクトのルーチンで符号拡張を確認 |
| `$0420` | オブジェクトフラグ | 確定（bit6） | bit6 = 見た目の向き（`$40`=右、`$00`=左） |
| `$0440` | プレイヤー X座標（画面単位） | 推定 | 24bit座標の最上位 |
| `$0460` | プレイヤー X座標（ピクセル） | 推定 | 24bit座標の中位 |
| `$0480` | プレイヤー X座標（サブピクセル） | 推定 | 24bit座標の下位 |
| `$2D` / `$2E` / `$2F` | 移動前のX座標の退避（`$0440`/`$0460`/`$0480`） | 確定 | `$8922` で保存 |
| `$15` | ステージ右端の画面番号？ | 推定 | `$8922` の右端チェックで使用 |
| `$1F` / `$20` | スクロール位置？ | 推定 | `$D65D` で使用 |
| `$23` | コントローラ入力（押しっぱなし） | 確定 | ビット配置は下表 |
| `$2C` | プレイヤー状態番号 | 推定 | 速度テーブルのインデックス（5=歩き、6=空中） |
| `$32` / `$33` | 足元2点のタイル属性 | 確定 | `$8C6A` で書き込み |
| `$3D` | 不明 | — | `== 3` かつ `$2C != 6` で速度が0になる |
| `$3E` | 慣性速度（下位） | 確定 | |
| `$3F` | 慣性速度（上位） | 確定 | |
| `$40` | 床モード | 確定（bit7） | `$00`=通常床、`$80`=氷、下位4bit≠0=コンベア（推定） |
| `$42` | **移動方向** | **確定** | `$40`=右、`$00`=左。座標移動（`$8922`）とスクロール（`$D65D`）が参照 |
| `$4B` | 無敵時間？ | 推定 | トゲ判定で0のときだけミス |
| `$AF` | コンベアの向き？ | 推定 | `$0044[$40]` から設定。`$88A3` で向きと比較 |
| `$50` / `$4F` | コンベアの速度（上位 / 下位）？ | 推定 | 床判定で `$01.00`（1.0 px/F）に設定 |
| `$35` / `$37` / `$F9` | はしご関係？ | 不明 | 接地判定の例外処理で使用。`$37` は右端チェックでも使用 |

### `$23` のビット配置

| bit | 7 | 6 | 5 | 4 | 3 | 2 | 1 | 0 |
|---|---|---|---|---|---|---|---|---|
| ボタン | → | ← | ↓ | ↑ | Start | Select | B | A |

- `$23 & $C0` = 左右キー、`$23 & $30` = 上下キー

---

## 3. ROM テーブル

### 3.1 減速テーブル `$8909`（3バイト）

1フレームごとに慣性 `$3F:$3E` から引く量。

| X | 選択条件 | 値 | px/フレーム |
|---|---|---|---|
| 0 | `$2C == 6`（空中） | `$80` | 0.5 |
| 1 | 左右キーなし | `$02` | 約0.0078 |
| 2 | 左右キーあり（`$23 & $C0`） | `$04` | 約0.0156 |

### 3.2 速度テーブル `$890C`（上位） / `$8917`（下位）（各11バイト）

| `$2C` | 上位 | 下位 | 速度 | px/フレーム | 状態（推測） |
|---|---|---|---|---|---|
| 0 | `$00` | `$00` | `00.00` | 0 | 立ち |
| 1 | `$00` | `$00` | `00.00` | 0 | ? |
| 2 | `$00` | `$90` | `00.90` | 0.5625 | ? |
| 3 | `$00` | `$00` | `00.00` | 0 | ? |
| 4 | `$00` | `$20` | `00.20` | 0.125 | 歩き出し（つま先立ち） |
| 5 | `$01` | `$60` | `01.60` | 1.375 | **歩き** |
| 6 | `$01` | `$50` | `01.50` | 1.3125 | 空中（ジャンプ・落下） |
| 7 | `$00` | `$80` | `00.80` | 0.5 | ?（被ダメージのノックバック？） |
| 8〜10 | `$00` | `$00` | `00.00` | 0 | ? |

### 3.3 足元オフセット / 床モードテーブル `$8CED`〜`$8CF3`

| アドレス | 内容 | 値 |
|---|---|---|
| `$8CED` / `$8CEE` | 足元2点の Xオフセット（下位） | 未確認 |
| `$8CEF` / `$8CF0` | 足元2点の Xオフセット（上位） | 未確認 |
| `$8CF1` | 床モード（タイル属性5） | 未確認（下位4bit≠0 のはず） |
| `$8CF2` | 床モード（タイル属性6） | 未確認（下位4bit≠0 のはず） |
| `$8CF3` | 床モード（タイル属性7 = 氷） | `$80` |

※ `$88A3` で「`$40` の下位4bitが0なら通常床」として扱っているため、コンベアの床モードは下位4bitが0以外のはず。

---

## 4. 処理A: 床判定（`$8C6A`〜`$8CEC`）

`$40` を書き込んでいるルーチン。

### 4.1 処理の流れ

```
; (1) 足元2点のタイル属性を取得（X = 1 → 0）
$08:$09 = $0440:$0460 + ($8CEF[X]:$8CED[X])
JSR $CB9F                ; タイル属性 → $00
$32,X = $00

; (2) 特殊な床の判定
$40 = 0
for X = 1 → 0:
    attr = $32,X
    if (5 <= attr < 8):
        $40 = $8CF1[attr - 5]
        if ($40 bit7):              ; 氷
            接地 = 1 で終了
        else:                       ; コンベア？
            $AF = $0044[$40], $50 = 1, $4F = 0
            接地 = 1 で終了
    if (attr == 3 && $4B == 0):     ; トゲ？
        $2C = 0, JMP $C10B          ; ミス処理？

; (3) 特殊な床がなかった場合
接地($00) = ($32 | $33) & 1         ; 属性の bit0 = 足場あり

; (4) $35 が絡む例外（はしご関係？）
if ($35 == 1): $00 = 1
else if ($35 != 0 && $F9 bit7 && ($23 & $30)): $37 = 1, $00 = 入力値
```

### 4.2 ポイント

- **X=1 → X=0 の順で調べ、最初に見つかった特殊な床が優先**される。片足だけ氷にかかっていても滑る。
- タイル属性（推定）: `0`=空中、`1`=ブロック、`2`=はしご、`3`=トゲ、`5`/`6`=コンベア？、`7`=氷
- 接地判定は「どちらかの足の属性が奇数」で成立する。

---

## 5. 処理B: 横移動速度と慣性（`$880D`〜`$88CA`）

### 5.1 処理の流れ

```
; (1) 基本速度をセット
$0600:$0620 = $890C[$2C] : $8917[$2C]
if ($3D == 3 && $2C != 6): 速度 = 0

; (2) 床モードで分岐
if ($40 bit7 == 0):                         ; 通常床・コンベア
    if (慣性 == 0): → (5) へ
    else: → (3) 減速へ
else:                                       ; 氷
    if (($0420 & $40) != $42): → (3) 減速へ ; 向きが変わった
    if (速度 < 慣性): → (3) 減速へ          ; キーを離した等
    慣性 = 速度, $42 = ($0420 & $40) → (5) へ ; 慣性を記録

; (3) 減速
X = ($2C == 6) ? 0 : (($23 & $C0) ? 2 : 1)
慣性 -= $8909[X]                             ; 16bit減算
if (慣性 < 0 || 慣性 < $0080):               ; 0.5px未満で停止
    慣性 = 0
    $42 = ($0420 & $40)                      ; ここで向きが追いつく
else:
    速度 = 慣性                               ; 滑り中の速度で上書き
    → (5) へ                                  ; $42 は更新しない

; (5) $889E: 床モードの後処理
if ($40 bit7): RTS                           ; 氷はここで終わり
if (($40 & $0F) == 0):                       ; 通常床 → $88FA
    if (慣性 != 0): RTS                       ; 滑り中は $42 を更新しない
    → $8901                                   ; 慣性0なら $42 = 向き（推定）
; --- (6) $88A7: コンベア ---
if (($0420 & $40) == $AF): → $88E4           ; コンベアと同じ向き（未確認）
速度 -= $50:$4F                              ; コンベアに逆らって歩く
if (速度 >= 0):
    $42 = ($0420 & $40), RTS                 ; 向いている方向へ進む
else:
    → $88CB                                  ; コンベアに押し戻される（未確認）
```

### 5.2 ポイント

- 通常床（`$40` bit7 = 0）では慣性を**記録しない**。ただし残っている慣性は減衰させる。
  → **氷から通常床に移っても、残った慣性が消えるまでしばらく滑る**（実機で確認済み。C++側は実装済み）。
- 減速中は `$42` を更新しない。反転しても、滑り終わるまでは前の向きに動き続ける。
- 空中（`$2C == 6`）では減速量が `$80` と大きく、慣性はほぼ一瞬で消える（6.3節）。
- 通常床では、**慣性が0のときだけ** `$42` を向きに合わせる（`$88FA`）。慣性が残っている間は、通常床でも `$42` は前の向きのまま。
  - `$8901`〜`$8908` は8バイトで、直後に減速テーブル `$8909` が続く。`LDA $0420 / AND #$40 / STA $42 / RTS`（`AD 20 04 29 40 85 42 60`）がちょうど8バイトなので、この処理と推定（未確認）。
- コンベアに逆らって歩くと、歩行速度からコンベアの速度（1.0 px/F？）を引いた速さで進む。

---

## 6. 処理C: X座標の移動とスクロール（`$42` の参照先）

`$42` に読み込みブレークポイントを張ると、毎フレーム次の3か所で止まる。

| アドレス | バンク | 内容 |
|---|---|---|
| `$8935` | 0E | **X座標の移動**。`$42` で右と左（`$89AB`）に分岐 |
| `$D66D` | 0F | **スクロール**。`$42` で右（`$D6E5`）と左に分岐 |
| `$8840` | 0E | 5章の速度処理での向きの比較 |

### 6.1 X座標の移動（`$8922`）

```
$2D:$2E:$2F = $0440:$0460:$0480   ; 移動前の座標を退避
$00 = 0
if (($42 & $40) == 0): → $89AB    ; 左へ移動
; 右へ移動
if ($0440 == $15 && $0460 >= $EC):
    $37 = 2, JMP $8A12            ; ステージ右端の処理？
...
```

### 6.2 実機で確認できた挙動

- **前に滑っている最中にダメージを受けると、ノックバックの方向（後ろ）へ、残っていた慣性の速度で進む**（実機で確認済み）。
  - 解釈: ノックバック処理が `$42` を後ろ向きに書き換える一方で、見た目の向き `$0420` は前のまま。そのため氷の上では「向き ≠ `$42`」となって減速の処理に入り、`速度 = 慣性` のまま `$42` の方向（後ろ）へ移動する。
  - 慣性が `$0080` 未満になると `$42` が `$0420` の向きに戻り、通常の速度テーブルの値（ノックバック中なら 0.5 px/F？）に戻る。
  - ノックバック処理が `$42` を書いている箇所は未確認（8章）。
- **氷床から通常床に移った直後に反転するケース**は、ロックマン2のステージ内に氷床と通常床が連続する場所がないため、実機では確認できない。
  - ただしコード上は `$88FA` により、慣性が残っている間は通常床でも `$42` が更新されない。つまり**氷と同じく、慣性が消えるまで前の向きに滑り続ける**。

### 6.3 ジャンプしたとき（コードからの推定）

空中に出ると、`$2C = 6` によって減速量が `$80` になるため、慣性は1〜2フレームで消える。

| 空中フレーム | 慣性（全速 `$0160` から） | 速度 |
|---|---|---|
| 1F目 | `$0160 − $80 = $00E0`（≥ `$80`） | **0.875 px/F**（慣性で上書き） |
| 2F目 | `$0060`（< `$80`）→ 0 | 1.3125 px/F（空中の通常速度） |

- 慣性が `$0100` 未満でジャンプした場合は、1F目でリセットされる。
- 「空中に出たら慣性を0にする」と簡略化しても見た目はほぼ同じ。忠実に再現するなら上の挙動にする。
- 実測（フレーム送りで `$0600`/`$0620` と `$3E`/`$3F` を確認）は未実施。

---

## 7. 滑り量の計算

慣性が `$0080`（0.5 px/F）を下回ったフレームで停止する。初速を v₀、減速量を d とすると:

- 滑るフレーム数: **n = ⌊(v₀ − 0x80) / d⌋**
- 滑る距離（1/256 px）: **n·v₀ − d·n(n+1)/2**

### 7.1 初速 1.375 px/F（`$0160`）からの値

| 減速量 d | ケース | フレーム数 | 距離 |
|---|---|---|---|
| 1 | — | 224F | 約209.6px |
| **2** | **キーを離した** | **112F（約1.9秒）** | **約104.6px（約6.5タイル）** |
| 3 | — | 74F | 約69.2px |
| **4** | **逆方向キーを入れた** | **56F** | **約52.1px** |
| 8 | — | 28F | 約25.8px |
| **`$80`** | **空中** | **1F** | **0.875px** |

※ 理論値。FCEUX の Frame Counter で実測して答え合わせすること。

### 7.2 注意点

この計算は**入力を変えない場合**だけ成り立つ。実際には減速量が毎フレームの入力で変わる。

- 左右キーを押しているかどうか（d = 2 と 4）
- 滑り中に同じ向きを押して状態が歩き（1.375）に戻れば、その場で全速に復帰する。
- 歩き出し（`$2C=4`、0.125 px/F）の数フレームは速度が慣性より小さいため、d = 4 で減速が続く。

ゲーム本体では `UpdateWalkSpeed` を毎フレーム回し、`CalcSlide` はテストやデバッグ表示に使う。

---

## 8. C++20 実装サンプル

RetroEngine コーディング規約（PG-001）に合わせた参考実装。タイル属性の取得、ミス処理、コンベア処理は既存のエンジン側に合わせて差し替えること。

```cpp
//==============================================================================
// PlayerMovement.h
// Mega Man 2 player horizontal movement and ice-floor sliding (bank 0E)
//==============================================================================
#pragma once

#include <array>
#include <cstdint>

namespace physics
{
    /// 8.8 fixed point (high byte = pixel, low byte = 1/256 pixel)
    using Fixed88 = std::uint16_t;

    /// Tile attribute returned by $CB9F
    /// NOTE: names of 3, 5, 6 are guesses
    enum class TileAttr : std::uint8_t
    {
        Air       = 0,
        Solid     = 1,
        Ladder    = 2,
        Spike     = 3,
        ConveyorA = 5,
        ConveyorB = 6,
        Ice       = 7,
    };

    /// Controller bits ($23)
    inline constexpr std::uint8_t kPadRight     = 0x80;
    inline constexpr std::uint8_t kPadLeft      = 0x40;
    inline constexpr std::uint8_t kPadDown      = 0x20;
    inline constexpr std::uint8_t kPadUp        = 0x10;
    inline constexpr std::uint8_t kPadLeftRight = kPadLeft | kPadRight;

    /// Direction bit ($0420 bit6 / $42)
    inline constexpr std::uint8_t kFacingRight = 0x40;

    /// Player state ($2C)
    inline constexpr std::uint8_t kStateAirborne = 6;

    /// Walk speed table ($890C / $8917), indexed by player state
    inline constexpr std::array<Fixed88, 11> kWalkSpeedTable =
    {
        0x0000, 0x0000, 0x0090, 0x0000, 0x0020,
        0x0160, 0x0150, 0x0080, 0x0000, 0x0000, 0x0000,
    };

    /// Slide deceleration table ($8909)
    /// [0] airborne, [1] no left/right input, [2] left/right input held
    inline constexpr std::array<Fixed88, 3> kSlideDecelTable = { 0x0080, 0x0002, 0x0004 };

    /// Inertia below this value stops sliding
    inline constexpr Fixed88 kSlideStopThreshold = 0x0080;

    /// Floor mode table ($8CF1), indexed by (tile attr - 5)
    /// TODO: confirm $8CF1 / $8CF2 (conveyor; low nibble must be non-zero)
    inline constexpr std::array<std::uint8_t, 3> kFloorModeTable = { 0x01, 0x02, 0x80 };

    /// Floor mode bits ($40)
    inline constexpr std::uint8_t kFloorModeSlippery     = 0x80;  ///< ice
    inline constexpr std::uint8_t kFloorModeConveyorMask = 0x0F;  ///< conveyor index

    /// Result of floor check
    enum class FloorResult
    {
        Normal,
        SpikeDeath,
    };

    /// Slide calculation result
    struct SlideResult
    {
        int           frames;    ///< frames until stop
        std::uint32_t distance;  ///< total distance (1/256 px)
    };

    /// Calculates slide frames/distance for a constant deceleration
    constexpr SlideResult CalcSlide(const Fixed88 initial, const Fixed88 decel)
    {
        SlideResult result{ 0, 0 };
        int inertia = initial;
        while (true)
        {
            inertia -= decel;
            if (inertia < static_cast<int>(kSlideStopThreshold))
            {
                break;
            }
            ++result.frames;
            result.distance += static_cast<std::uint32_t>(inertia);
        }
        return result;
    }

    static_assert(CalcSlide(0x0160, 0x02).frames   == 112);
    static_assert(CalcSlide(0x0160, 0x02).distance == 26768);  // 104.56px
    static_assert(CalcSlide(0x0160, 0x04).frames   == 56);
    static_assert(CalcSlide(0x0160, 0x80).frames   == 1);      // airborne

    /// Player horizontal movement (ports $880D, $8922 and $8C6A)
    class PlayerMovement
    {
    public:
        /// Port of $8C6A: decides floor mode ($40) and ground contact
        /// @param foot_attrs        tile attributes of the two foot points ($32, $33)
        /// @param invincible_timer  $4B
        FloorResult CheckFloor(const std::array<TileAttr, 2>& foot_attrs,
                               const std::uint8_t invincible_timer);

        /// Port of $880D: sets walk speed and applies ice inertia
        /// @param state    player state ($2C)
        /// @param facing   $0420 & 0x40
        /// @param buttons  held buttons ($23)
        void UpdateWalkSpeed(const std::uint8_t state,
                             const std::uint8_t facing,
                             const std::uint8_t buttons);

        /// Port of $8922 (part): signed X delta for this frame (1/256 px)
        /// NOTE: direction comes from $42, not from facing ($0420)
        int GetMoveDelta() const
        {
            const int direction = ((_move_dir & kFacingRight) != 0) ? 1 : -1;
            return direction * static_cast<int>(_speed);
        }

        /// Knockback overwrites $42 while facing ($0420) is kept
        /// TODO: confirm where the damage routine writes $42
        void SetMoveDirection(const std::uint8_t direction) { _move_dir = direction; }

        Fixed88 GetSpeed() const { return _speed; }
        std::uint8_t GetMoveDirection() const { return _move_dir; }
        bool IsOnGround() const { return _on_ground; }

    private:
        bool isSlippery_() const { return (_floor_mode & kFloorModeSlippery) != 0; }
        void postFloorMode_(const std::uint8_t facing);

        Fixed88      _speed      = 0;  ///< $0600:$0620
        Fixed88      _inertia    = 0;  ///< $3F:$3E
        std::uint8_t _move_dir   = 0;  ///< $42
        std::uint8_t _floor_mode = 0;  ///< $40
        bool         _on_ground  = false;
    };
}
```

```cpp
//==============================================================================
// PlayerMovement.cpp
//==============================================================================
#include "PlayerMovement.h"

namespace physics
{
    FloorResult PlayerMovement::CheckFloor(const std::array<TileAttr, 2>& foot_attrs,
                                           const std::uint8_t invincible_timer)
    {
        _floor_mode = 0;

        // NOTE: ROM checks index 1 first; the first special floor wins
        for (int i = 1; i >= 0; --i)
        {
            const auto attr = static_cast<std::uint8_t>(foot_attrs[i]);

            if (attr >= 5 && attr < 8)
            {
                _floor_mode = kFloorModeTable[attr - 5];
                if (!isSlippery_())
                {
                    // TODO: conveyor setup ($AF = $0044[mode], $50:$4F = 0x0100)
                }
                _on_ground = true;
                return FloorResult::Normal;
            }

            if (attr == static_cast<std::uint8_t>(TileAttr::Spike) && invincible_timer == 0)
            {
                return FloorResult::SpikeDeath;  // $2C = 0, JMP $C10B
            }
        }

        const auto a0 = static_cast<std::uint8_t>(foot_attrs[0]);
        const auto a1 = static_cast<std::uint8_t>(foot_attrs[1]);
        _on_ground = ((a0 | a1) & 0x01) != 0;

        // TODO: ladder exception using $35 / $37 / $F9
        return FloorResult::Normal;
    }

    void PlayerMovement::UpdateWalkSpeed(const std::uint8_t state,
                                         const std::uint8_t facing,
                                         const std::uint8_t buttons)
    {
        _speed = kWalkSpeedTable[state];
        // TODO: if ($3D == 3 && state != kStateAirborne) speed = 0

        bool decelerate = false;
        if (!isSlippery_())
        {
            decelerate = (_inertia != 0);
        }
        else
        {
            decelerate = (facing != _move_dir) || (_speed < _inertia);
            if (!decelerate)
            {
                _inertia  = _speed;
                _move_dir = facing;
            }
        }

        if (decelerate)
        {
            std::size_t index = 1;
            if (state == kStateAirborne)
            {
                index = 0;
            }
            else if ((buttons & kPadLeftRight) != 0)
            {
                index = 2;
            }

            const int next = static_cast<int>(_inertia) - static_cast<int>(kSlideDecelTable[index]);
            if (next < static_cast<int>(kSlideStopThreshold))
            {
                _inertia  = 0;
                _move_dir = facing;
            }
            else
            {
                _inertia = static_cast<Fixed88>(next);
                _speed   = _inertia;
            }
        }

        postFloorMode_(facing);  // $889E
    }

    void PlayerMovement::postFloorMode_(const std::uint8_t facing)
    {
        if (isSlippery_())
        {
            return;  // ice: RTS
        }

        if ((_floor_mode & kFloorModeConveyorMask) == 0)
        {
            // $88FA: normal floor updates $42 only when inertia is zero
            if (_inertia == 0)
            {
                _move_dir = facing;  // $8901 (inferred)
            }
            return;
        }

        // TODO: conveyor ($88A7-$88CA, $88CB, $88E4)
        (void)facing;
    }
}
```

---

## 9. 未解明事項（TODO）

### 完了

- [x] **滑る向きの参照先**: 座標移動（`$8922`）とスクロール（`$D65D`）は `$42` を参照する
- [x] **ダメージ中の挙動**: 前に滑っている最中のノックバックは、後ろ向きに慣性の速度で進む（実機で確認）

### 未完了

- [ ] **`$8901`〜`$8908`**: `$42 = $0420 & $40` の処理か確認（`$88FA` 自体は解析済み）
- [ ] **ノックバック処理が `$42` を書く箇所**: 被ダメージ時に `$42` に書き込みブレークポイント
- [ ] **`$8CED`〜`$8CF3` の値**: 足元2点のXオフセットと、床モードテーブル（属性5, 6）
- [ ] **足元のY座標**: `$CB9F` が参照するY座標を、`$8C6A` より前のどこで設定しているか
- [ ] **`$3D == 3` の意味**: 速度が強制的に0になる条件
- [ ] **`$35` / `$37` / `$F9`**: 接地判定の例外処理（はしご関係？）
- [ ] **コンベア処理**: `$88CB`（押し戻し）、`$88E4`（同じ向き）、`$0044` テーブル
- [ ] **処理順**: 1フレーム内で床判定（`$8C6A`）、速度処理（`$880D`）、座標移動（`$8922`）がどの順に呼ばれるか
- [ ] **実測**: 滑るフレーム数（112F / 56F）と、ジャンプ直後の1フレーム（0.875 px/F）を FCEUX で確認

### 確認不可

- 氷床→通常床に移った直後に反転するケース（原作のステージに該当する場所がない）。コード上は、慣性が消えるまで前の向きに滑り続ける（6.2節）

---

## クレジット

このドキュメントは **Claude（Anthropic）** が、ユーザーから提供された FCEUX デバッガーの逆アセンブル結果、RAM の観測値、実機での確認結果をもとに作成しました。
解析内容には推測が含まれます（表の「確度」欄を参照）。実機で確認したうえで実装してください。

- 作成: Claude（Anthropic / Claude Opus 5.5）
- 作成日: 2026-12-13
- 更新日: 2026-12-13（`$42` の参照先、`$88A3` のコンベア処理、ノックバックの挙動、ジャンプ直後の挙動、滑り量の計算式を追記）
- 更新日: 2026-12-13（`$88FA` の通常床での `$42` の更新条件を追記）
