# binport

実行ファイル (ELF / Windows の EXE) の中からソースコードを探し、見つかったら
**ELF → EXE (Windows)**・**EXE → ELF (Android・Bionic Runner)** 用に作り直す一式を作るコマンドです。
Bionic Runner の簡易端末 (TERM=dumb) で、番号を打って操作します。

## できること・できないこと

- 調べる: 形式 (ELF / PE)・CPU・種類 (静的リンク / bionic / glibc / Windows のコンソール・GUI / .NET)・作ったコンパイラ・
  中に書かれたソースのファイル名・後ろにくっついたデータ (zip / 7z / PyInstaller など)
- ソースを探す:
  - 実行ファイルの中に文章として入っているソース (clang の `-gembed-source` で埋め込んだもの、文字列として入ったスクリプトなど)
  - 後ろにくっついた zip / 7z の中のソースのファイル (Python の起動用 exe など。同梱の 7z で開く)
  - ソースやスクリプトのファイルそのもの
  - 標準ライブラリの部品 (stdio.h など) は「標準ライブラリの部品」と表示し、変換には使わない
- 作り直す:
  - C・C++・Go・Rust: ソース・`build.sh`・GitHub Actions の `.github/workflows/build.yml`・`README.txt` を作り、zip にもする
    - EXE 用: C/C++ は zig (x86_64-windows-gnu / aarch64-windows-gnu)、Go は GOOS=windows、Rust は x86_64-pc-windows-gnu
    - ELF 用: C/C++ は Android NDK (bionic・arm64)、Go は静的リンクの linux/arm64、Rust は aarch64-unknown-linux-musl (静的)
  - シェル・Python・Lua: ビルドしなくても動くので、そのまま使える形で出す
  - 相手の OS に無い機能 (unistd.h・fork・windows.h・MessageBox など) を使っていたら警告する

**できないこと:** ソースが入っていない普通の実行ファイル (機械語だけのもの) から元のソースを作ることはできません。
そのときは見つかった手がかり (ソースのファイル名・コンパイラ) だけを表示します。
C# (.NET) や Java は保存だけで、変換の一式は作りません (.NET の exe は Bionic Runner の「ソースコードの復元」を使ってください)。
この端末にはコンパイラが無いので、変換後のビルドは GitHub Actions (または PC) で行います。

## ビルド

### GitHub Actions (PC が無くてもよい)

1. GitHub で新しいリポジトリを作る
2. `binport.c` と `.github/workflows/build.yml` を入れる (「Add file」→「Create new file」で、名前に
   `.github/workflows/build.yml` と打って中身を貼ると、フォルダも作られる)
3. 「Actions」タブで build が緑になったら開き、「Artifacts」の **binport** をダウンロード (zip を展開すると `binport`)

### PC で (Android NDK)

```sh
"$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/aarch64-linux-android24-clang" -O2 -Wall -o binport binport.c
```

## 使い方

```
binport [調べるファイル] [保存先のフォルダ]
```

- 引数を省くと、入力欄でファイルのパスを聞きます。保存先を省くと `$HOME/binport-out` です。
- 端末にコピーしたら `chmod 755 binport` してから実行します。

### 例 1: EXE から ELF 用の一式を作る

```
binport /sdcard/Download/tool.exe /sdcard/binport-out
```

結果が出たら、入力欄に次のように打ちます。

| 入力 | 意味 |
|---|---|
| `1` | 見つかったソースの一覧 |
| `2` → `1` | 1 番のソースを表示する (200 行まで) |
| `3` → (Enter) | 見つかったソースをすべて `保存先/名前_source/` に保存 |
| `4` → (Enter) | 変換の一式を `保存先/名前-to-elf/` (と `.zip`) に作る |
| `5` → `/sdcard/Download/app` | 別のファイルを調べる |
| `0` か `q` | 終わる |

`4` を選ぶと、必要に応じて次を聞かれます。
- ソースが文章のファイルのとき: `1` (Windows の EXE 用) / `2` (Android の ELF 用)
- EXE 用のとき: `1` (64bit の PC・x64) / `2` (ARM64 の Windows)
- 言語やソースが複数あるとき: 使う番号 (例: `1 3`。Enter ですべて)
- 保存先: Enter でそのまま、またはフォルダのパス

### 例 2: できた一式をビルドする

作られたフォルダの `README.txt` のとおり、中身を GitHub の新しいリポジトリに入れると、
Actions がビルドして Artifacts から EXE / ELF を取り出せます。
