# 擬似rootを使ってなにか作って (root_2194045d)

Bionic Runner の「擬似 root」を使う、システムファイル探検 & hosts エディタ。
- 状態: Bionic Runner の有無、擬似 root が働いているか (id -u が 0 か)
- システムのファイルを見る: /root/Androidsysfile 以下をフォルダ単位で閲覧、テキストは中身を表示 (読むだけ)
- hosts を書き換える: /system/etc/hosts の写しに行を追加・このアプリが足した行だけ削除・最初の内容に戻す
- コマンドは1回ずつ `site.springcat.bionicrunner.action.PSEUDO_SU` で依頼。入力は検証し ' で囲んで渡す

ビルド: `SDK=<build-tools r34・platform 35> D8="java -cp r8.jar com.android.tools.r8.D8" ./build.sh`
