package jp.springcat.arm32;

import android.graphics.Bitmap;

/** libmandel.so (armeabi-v7a 専用) */
final class Native {
    static { System.loadLibrary("mandel"); }
    /** @return 描画にかかったマイクロ秒 (失敗時 -1) */
    static native long render(Bitmap bmp, double cx, double cy, double scale, int maxIter, boolean neon);
    static native String info();
}
