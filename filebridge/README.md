# FileBridge (Android)

スマホ⇔タブレットで、**USBケーブル直結とテザリングを同時に使って**ファイルを送るアプリ。

- USB: Android Open Accessory (AOA)。OTGでつないだ側(ホスト)が相手を自動でアクセサリモードに切替
- テザリング: Wi-Fiテザリング / USBテザリング / 同じWi-Fi 上でTCP。UDPブロードキャストとゲートウェイ宛てで自動発見
- ファイルを1MBチャンクに分け、各経路が空き次第取りに行く(速い経路ほど多く運ぶ)。CRC32検証、切断時は他の経路で再送
- 受信はダウンロード/FileBridge へチャンク単位で直接書くので、500MB以上でもメモリは数MBのみ
- 複数ファイル選択・共有メニューからの送信に対応

## テスト
`test/CoreTest.java` … JVM上で 500MB を速度の違う2経路で送信、途中で1経路切断、双方向同時送信、0バイトを検証

## ビルド
`SDK=<build-tools r34(android-14/) と platform android-35 を展開した場所> D8="java -cp r8.jar com.android.tools.r8.D8" ./build.sh`
