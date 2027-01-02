# `<localbase>` の rule の書き方

rule は **受け取る側** で、合言葉の合ったデータを受け取るかどうかを決めます。Firebase のルールに似せた、
小さな独自の言語です。

```
<localbase>
pass: 123456
rule {
  chat {                          # localbase.send("chat", …) で送られたもの
    allow: data.text is string && data.text.length <= 200
    deny:  data.text.contains("NG")
    limit: 5 / 1                  # 同じ相手から 1 秒に 5 回まで
    size:  1000                   # JSON で 1000 バイトまで
  }
  game.* {                        # * は何でも (game.move・game.end など)
    allow: data.x is int && data.x >= 0 && data.x < 10
  }
  * { allow: true }               # ほかの名前もすべて受け取る
}
</localbase>
```

## 大きな決まり

- `rule {}` (空) か、rule を書かないとき: **すべて受け取る**
- 名前の欄を 1 つでも書いたら、**どの欄にも当てはまらない名前は受け取らない**
  (ほかも受け取るなら、最後に `* { allow: true }` を書く)
- 当てはまる欄は 1 つだけ: 名前がそのまま同じ欄を先に探し、無ければ `*` を使った欄を書いた順に探す
- 書き方に誤りがあると、安全のため **何も受け取らない**。理由はページのコンソールに出る
- 判定は受け取る側だけ。送る側には何も知らせない (断られたデータは、ただ届かない)

## 欄の中に書くもの (1 行に 1 つ。`;` で区切っても同じ)

| 書き方 | 意味 |
|---|---|
| `allow: 式` | 式が真なら受け取る。いくつか書いたら、どれか 1 つが真なら受け取る。書かなければ受け取る |
| `deny: 式` | 式が真なら断る (allow より先に調べる) |
| `limit: 回数 / 秒数` | 同じ相手から、その秒数の間に受け取るのはその回数まで (例: `limit: 10 / 1`) |
| `size: バイト数` | JSON にした大きさがそれより大きければ断る |

調べる順: size → deny → allow → limit (limit は、ほかを通ったものだけ数える)。

## 式

| 書き方 | 意味 |
|---|---|
| `data` | 届いたデータ (送る側の `localbase.send` の 2 つ目) |
| `name` | 名前 (`localbase.send` の 1 つ目) |
| `from` | 送った相手の番号 (12 文字) |
| `now` | 今の時刻 (1970 年からのミリ秒) |
| `123`・`"文字"`・`'文字'`・`true`・`false`・`null`・`[1, 2]` | 値 |
| `data.a.b`・`data["a"]`・`data.list[0]` | 中身を取り出す。無いところは `null` (エラーにはならない) |
| `&&` `\|\|` `!` (`and` `or` `not` も可) | かつ・または・ではない |
| `==` `!=` `<` `<=` `>` `>=` | 比べる (大きさ比べは数どうしか文字どうし) |
| `+` `-` `*` `/` `%` | 計算 (`+` は文字をつなぐのにも使える) |
| `x is 型` | 型: `string` `number` `int` (整数) `boolean` `null` `array` `object` `any` (null 以外) |
| `x in [ … ]` | 並びの中にあるか |
| `x.length` | 文字の数・並びの数・中身の数 |
| `x.contains(y)` `x.startsWith(y)` `x.endsWith(y)` | 文字 (contains は並びにも) |
| `x.has("鍵")` | その鍵があるか |
| `# …`・`// …` | 説明 (無視される) |

式の途中で困ったこと (数ではないものの大きさ比べ・0 で割るなど) が起きたら、allow は偽 (受け取らない)、
deny は真 (断る) になります。

## 例

```
rule {
  # 位置: 盤の中の整数だけ。1 秒に 30 回まで
  move { allow: data.x is int && data.y is int && data.x >= 0 && data.x < 8 && data.y >= 0 && data.y < 8; limit: 30 / 1 }
  # チャット: 100 文字まで、URL は断る
  chat {
    allow: data.text is string && data.text.length <= 100
    deny: data.text.contains("http")
  }
  # 色は決まったものだけ
  color { allow: data in ["red", "blue", "green"] }
}
```
