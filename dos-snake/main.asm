; ============================================================
;  SNAKE (ヘビゲーム)  ─ MS-DOS .COM  (8086 実モード)
;  ビルド: nasm -f bin -o app_fd246083.com main.asm
;
;  操作: 矢印キー または W A S D で向きを変える
;        * (えさ) を食べると伸びて速くなる。壁か自分に当たると終わり
;        Esc でいつでも終了
;  画面はテキスト 80x25 (B800h に直接書き込み)。文字は英語のみ。
; ============================================================
        org 100h
        bits 16

COLS    equ 80
ROWS    equ 25
MAXLEN  equ 2000                ; リングバッファの長さ (画面のマス数)

A_WALL  equ 19h                 ; 青地に明るい青
A_HEAD  equ 0Eh                 ; 黄
A_BODY  equ 0Ah                 ; 明るい緑
A_FOOD  equ 0Ch                 ; 明るい赤
A_TEXT  equ 0Fh                 ; 白
A_BAR   equ 70h                 ; 灰色地に黒 (上の帯)

start:
        mov ax, 0003h           ; テキスト 80x25・16色
        int 10h
        mov ah, 01h             ; カーソルを消す
        mov cx, 2000h
        int 10h
        mov ax, 0B800h
        mov es, ax              ; ES = 画面のメモリ

        xor ah, ah              ; 乱数の種 = 時計のカウント
        int 1Ah
        mov [seed], dx

; ------------------------------------------------------------ 新しいゲーム
new_game:
        call draw_field
        mov word [score], 0
        mov word [delay], 140   ; 1歩ごとの待ち時間 (ミリ秒)
        mov word [grow], 3
        mov word [dir], 2       ; 右向き (+2 バイト = 1列)
        mov word [nextdir], 2
        ; 頭を画面中央 (行12・列40) に置く
        mov ax, 12*COLS*2 + 40*2
        mov [body], ax
        mov word [head], 0
        mov word [tail], 0
        mov di, ax
        mov word [es:di], (A_HEAD << 8) | '@'
        call place_food
        call draw_status

; ------------------------------------------------------------ メインループ
main_loop:
        call read_keys          ; キーを見る (待たない)
        cmp byte [quit], 1
        je exit_game

        mov ax, [delay]
        call wait_ms

        ; 真後ろには曲がれない
        mov ax, [nextdir]
        mov bx, [dir]
        neg bx
        cmp ax, bx
        je .keepdir
        mov [dir], ax
.keepdir:
        ; 伸びていないときは先にしっぽを消す (しっぽの後を追えるように)
        cmp word [grow], 0
        jne .nocut
        mov bx, [tail]
        shl bx, 1
        mov di, [body + bx]
        mov word [es:di], 0720h ; 空白
        mov ax, [tail]
        inc ax
        cmp ax, MAXLEN
        jb .t1
        xor ax, ax
.t1:    mov [tail], ax
        jmp .move
.nocut:
        dec word [grow]
.move:
        ; 新しい頭の位置 = 今の頭 + 向き
        mov bx, [head]
        shl bx, 1
        mov si, [body + bx]     ; SI = 今の頭
        mov di, si
        add di, [dir]           ; DI = 新しい頭
        mov al, [es:di]         ; そこにある文字で当たり判定
        cmp al, '*'
        je .eat
        cmp al, ' '
        jne game_over
        jmp .advance
.eat:
        add word [score], 10
        add word [grow], 3
        cmp word [delay], 50    ; だんだん速く
        jbe .nofast
        sub word [delay], 6
.nofast:
        push di
        push si
        call beep
        call place_food
        call draw_status
        pop si
        pop di
.advance:
        mov word [es:si], (A_BODY << 8) | 'o'   ; 前の頭は体にする
        mov word [es:di], (A_HEAD << 8) | '@'
        mov ax, [head]
        inc ax
        cmp ax, MAXLEN
        jb .h1
        xor ax, ax
.h1:    mov [head], ax
        mov bx, ax
        shl bx, 1
        mov [body + bx], di
        jmp main_loop

; ------------------------------------------------------------ ゲームオーバー
game_over:
        call crash_sound
        mov ax, [score]
        cmp ax, [hiscore]
        jbe .nohi
        mov [hiscore], ax
.nohi:
        call draw_status
        mov si, msg_over1
        mov di, 11*COLS*2 + 24*2
        mov ah, 4Fh             ; 赤地に白
        call put_str
        mov si, msg_over2
        mov di, 13*COLS*2 + 24*2
        mov ah, 4Fh
        call put_str
.wait:
        xor ah, ah              ; キーを待つ
        int 16h
        cmp al, 27              ; Esc
        je exit_game
        cmp al, 13              ; Enter
        je new_game
        cmp al, ' '
        je new_game
        jmp .wait

; ------------------------------------------------------------ 終了
exit_game:
        call speaker_off
        mov ax, 0003h           ; 画面を元に戻す (カーソルも戻る)
        int 10h
        mov dx, msg_bye
        mov ah, 09h
        int 21h
        mov ax, 4C00h           ; DOS へ戻る
        int 21h

; ------------------------------------------------------------ キー入力
; たまっているキーをすべて読み、最後の向きを nextdir に入れる
read_keys:
.loop:  mov ah, 01h             ; キーがあるか (ZF=1 なら無し)
        int 16h
        jz .done
        xor ah, ah              ; 読む
        int 16h
        cmp al, 27
        je .esc
        cmp ah, 48h             ; ↑
        je .up
        cmp ah, 50h             ; ↓
        je .down
        cmp ah, 4Bh             ; ←
        je .left
        cmp ah, 4Dh             ; →
        je .right
        or al, 20h              ; 英字を小文字に
        cmp al, 'w'
        je .up
        cmp al, 's'
        je .down
        cmp al, 'a'
        je .left
        cmp al, 'd'
        je .right
        jmp .loop
.up:    mov word [nextdir], -COLS*2
        jmp .loop
.down:  mov word [nextdir], COLS*2
        jmp .loop
.left:  mov word [nextdir], -2
        jmp .loop
.right: mov word [nextdir], 2
        jmp .loop
.esc:   mov byte [quit], 1
.done:  ret

; ------------------------------------------------------------ 待ち時間
; AX = ミリ秒。BIOS の int 15h/86h (マイクロ秒) を使い、無ければ時計で待つ
wait_ms:
        push ax
        mov bx, 1000
        mul bx                  ; DX:AX = マイクロ秒
        mov cx, dx
        mov dx, ax
        mov ah, 86h
        int 15h
        pop ax
        jnc .ok
        ; 予備: 時計 (1/18.2秒) で最低1カウント待つ
        xor ah, ah
        int 1Ah
        mov bx, dx
.tick:  xor ah, ah
        int 1Ah
        cmp dx, bx
        je .tick
.ok:    ret

; ------------------------------------------------------------ 画面
draw_field:
        xor di, di              ; 全体を空白に
        mov ax, 0720h
        mov cx, COLS*ROWS
        rep stosw
        ; 上の帯 (行0)
        xor di, di
        mov ax, (A_BAR << 8) | ' '
        mov cx, COLS
        rep stosw
        ; 枠 (行1 と 行24)
        mov di, 1*COLS*2
        mov ax, (A_WALL << 8) | '#'
        mov cx, COLS
        rep stosw
        mov di, 24*COLS*2
        mov cx, COLS
        rep stosw
        ; 左右の枠 (行2〜23)
        mov di, 2*COLS*2
        mov cx, 22
.side:  mov [es:di], ax
        mov [es:di + (COLS-1)*2], ax
        add di, COLS*2
        loop .side
        ret

draw_status:
        mov si, msg_title
        xor di, di
        mov ah, A_BAR
        call put_str
        mov di, 15*2            ; スコア (15列目から5桁)
        mov ax, [score]
        call put_num
        mov di, 26*2            ; ハイスコア (26列目から5桁)
        mov ax, [hiscore]
        call put_num
        ret

; SI = 0 終わりの文字列, DI = 画面の位置, AH = 色
put_str:
.l:     lodsb
        or al, al
        jz .e
        stosw
        jmp .l
.e:     ret

; AX = 数 (5桁で表示), DI = 画面の位置
put_num:
        mov cx, 5
        add di, 8               ; 右端から書く
        mov bx, 10
.d:     xor dx, dx
        div bx
        add dl, '0'
        mov dh, A_BAR
        mov [es:di], dx
        sub di, 2
        loop .d
        ret

; ------------------------------------------------------------ えさ
place_food:
.try:   call random             ; 行 2〜23
        xor dx, dx
        mov bx, 22
        div bx
        add dx, 2
        mov ax, dx
        mov bx, COLS*2
        mul bx
        mov di, ax
        call random             ; 列 1〜78
        xor dx, dx
        mov bx, 78
        div bx
        inc dx
        shl dx, 1
        add di, dx
        cmp byte [es:di], ' '   ; 空いているマスにだけ置く
        jne .try
        mov word [es:di], (A_FOOD << 8) | '*'
        ret

; 乱数 (線形合同法)。AX に返す
random:
        mov ax, [seed]
        mov bx, 25173
        mul bx
        add ax, 13849
        mov [seed], ax
        ret

; ------------------------------------------------------------ 音 (PCスピーカー)
; BX = 分周値 (1193182 / 周波数)
tone_on:
        mov al, 0B6h            ; タイマー2・方形波
        out 43h, al
        mov al, bl
        out 42h, al
        mov al, bh
        out 42h, al
        in al, 61h
        or al, 3                ; スピーカーを有効に
        out 61h, al
        ret

speaker_off:
        in al, 61h
        and al, 0FCh
        out 61h, al
        ret

beep:                           ; えさを食べた音 (短く高い)
        mov bx, 1193            ; 約 1000Hz
        call tone_on
        mov ax, 30
        call wait_ms
        mov bx, 795             ; 約 1500Hz
        call tone_on
        mov ax, 30
        call wait_ms
        jmp speaker_off

crash_sound:                    ; ぶつかった音 (低く下がる)
        mov bx, 4000
.l:     push bx
        call tone_on
        mov ax, 20
        call wait_ms
        pop bx
        add bx, 1500
        cmp bx, 16000
        jb .l
        jmp speaker_off

; ------------------------------------------------------------ データ
msg_title db ' SNAKE  Score: 00000  Hi: 00000    Arrows/WASD: move   Esc: quit', 0
msg_over1 db '   GAME OVER!  Try again?       ', 0
msg_over2 db '  Enter/Space: retry  Esc: quit ', 0
msg_bye   db 'Thanks for playing SNAKE!', 13, 10, '$'
hiscore dw 0
quit    db 0

; ---- 初期値の要らないもの (ファイルには入らない)
section .bss
seed    resw 1
score   resw 1
delay   resw 1
grow    resw 1
dir     resw 1
nextdir resw 1
head    resw 1
tail    resw 1
body    resw MAXLEN             ; 体の位置 (画面メモリの位置) のリングバッファ
