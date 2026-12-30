# ytcap.sh — YouTubeライブを字幕で見る

音を出せない場所でも、配信の内容を字幕で追えるようにするシェルスクリプト。
配信の音声をその場で文字起こし(whisper.cpp、端末内で処理)して、ターミナルに字幕として流します。

## 使い方 (Android: Termux)
```sh
pkg install curl          # 初回のみ
curl -LO <このファイルのURL>/ytcap.sh && chmod +x ytcap.sh
./ytcap.sh https://www.youtube.com/watch?v=XXXXXXXXXXX
```
初回は ffmpeg・yt-dlp・whisper.cpp の導入とモデル(約150MB)のダウンロードを自動で行います(数分)。

YouTubeアプリはミュートで再生し、Termux を分割画面かポップアップで横に置くと、映像＋字幕で見られます。

## オプション
| | |
|---|---|
| `-m small` | 精度を上げる(重い)。速さ優先なら `-m tiny` |
| `-l en` | 英語の配信 (`auto` で自動判定) |
| `-s 8` | 1つの字幕の最大秒数。話の切れ目で自動的に区切ります |
| `-c cookies.txt` | 「ボットでないことを確認」と出るとき |
| `-o FILE` | 字幕の保存先 (既定: `~/ytcap-日時.txt`) |
| `-f FILE/URL` | YouTube以外の音声・動画 |

## しくみ
yt-dlp で音声だけ取得 → ffmpeg で 0.5 秒ずつ区切る → 音量が下がった所(話の切れ目)でまとめて whisper.cpp に渡す。
処理が配信に追いつかないときは古い部分を飛ばして最新に合わせます。
