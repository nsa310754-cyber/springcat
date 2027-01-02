# setjmp・longjmp (WebAssembly の例外処理) が使う印。WASI の libc が持っていないので、ここで用意する
.globl __c_longjmp
.tagtype __c_longjmp i32
__c_longjmp:
