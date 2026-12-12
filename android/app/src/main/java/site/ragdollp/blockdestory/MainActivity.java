package site.ragdollp.blockdestory;

import android.annotation.SuppressLint;
import android.app.Activity;
import android.content.ContentValues;
import android.content.Intent;
import android.content.res.AssetManager;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.provider.MediaStore;
import android.util.Base64;
import android.view.View;
import android.view.WindowManager;
import android.webkit.JavascriptInterface;
import android.webkit.ValueCallback;
import android.webkit.WebResourceRequest;
import android.webkit.WebResourceResponse;
import android.webkit.WebSettings;
import android.webkit.WebView;
import android.webkit.WebChromeClient;
import android.webkit.WebViewClient;

import java.io.ByteArrayInputStream;
import java.io.File;
import java.io.InputStream;
import java.io.OutputStream;

/**
 * Block Destroy を Android アプリとして動かすための WebView ラッパー。
 *
 * ゲーム本体 (assets/game.html) はオフラインで動作する。
 *
 * このラッパーが補っている WebView 固有の穴:
 *  - UserAgent に "BlockdestoryApp" を付与 (game.html の簡易ブラウザ判定を通す)
 *  - viewport 強制 + ズーム無効 (入力欄タップ時の自動拡大対策)
 *  - 没入フルスクリーン (スマホのシステムUIを隠す)
 *  - html2canvas を同梱アセットから供給 (スクリーンショットをオフラインで動かす)
 *  - blob/data の <a download> を横取りして端末へ保存 (スクショ/エクスポート)
 *  - 画面録画を WebView 直接キャプチャ (WebViewRecorder) で実装 (許可/選択画面なし)
 */
public class MainActivity extends Activity {

    private WebView webView;
    private androidx.webkit.WebViewAssetLoader assetLoader;

    // 同梱HTMLを配信する仮想の正規オリジン。reCAPTCHA Enterprise のキー設定に
    // このドメインを許可ドメインとして追加すると、オンライン時に reCAPTCHA が通る。
    static final String APP_ORIGIN = "https://appassets.androidplatform.net";

    static final int REQ_NOTIF_PERM = 4002;
    static final int REQ_FILE_CHOOSER = 4003;
    // 📷 WebView の <input type="file"> 用。写真/ファイル選択の結果を受け取るコールバック。
    private ValueCallback<Uri[]> filePathCallback = null;
    private volatile boolean recording = false;
    private WebViewRecorder webRecorder = null;

    // 📢 AdMob ネイティブアドバンス広告。WebView内のAdSenseから移行。
    static final String ADMOB_NATIVE_UNIT = "ca-app-pub-8357981710510236/8995507392";
    private com.google.android.gms.ads.nativead.NativeAd nativeAd = null;
    private android.widget.LinearLayout adContainer = null;

    // 💳 Google Play 課金 (アプリ内課金) の有効スイッチ。
    //   ▼ これを true にして、Play Console で下記SKUと同じ商品IDを登録し、
    //     Playストアで公開すれば課金が有効になる (コード変更は不要)。
    //   商品ID (= ゲーム側 _SKUS の sku 文字列):
    //     premium_monthly (定期購入) / gems_100 / gems_525 / gems_1300 /
    //     gems_14000 / vs_pass_week (以上は消費型)
    //   ※ 課金の売上受け取りには成人名義の Play デベロッパー/マーチャント口座が必要。
    static final boolean BILLING_ENABLED = true;
    private com.android.billingclient.api.BillingClient billingClient = null;
    private boolean billingReady = false;
    // 💳 ゲーム (JS) の準備ができるまで購入の通知を溜めておく (起動直後はまだ受け取る関数が無いため)
    private volatile boolean billingJsReady = false;
    private final java.util.List<com.android.billingclient.api.Purchase> pendingJsPurchases = new java.util.ArrayList<>();
    // 通知した購入 (token → Purchase)。JS から finish(token) が来たものだけ消費/承認する
    private final java.util.Map<String, com.android.billingclient.api.Purchase> knownPurchases = new java.util.HashMap<>();

    // 📱 targetSdk 35+ では edge-to-edge が強制され、setDecorFitsSystemWindows(true) が
    //   効かずにゲームがステータスバー/ナビバーの下へ潜り込む。システムバー(と切り欠き)の
    //   大きさ分だけ余白を付け、余白はゲーム背景と同じ 水色→ピンク で塗る。
    private void applySystemBarInsets(final View v) {
        try {
            v.setBackground(new android.graphics.drawable.GradientDrawable(
                    android.graphics.drawable.GradientDrawable.Orientation.TOP_BOTTOM,
                    new int[]{0xFFA8D8F0, 0xFFF2A0F1}));
            androidx.core.view.ViewCompat.setOnApplyWindowInsetsListener(v,
                new androidx.core.view.OnApplyWindowInsetsListener() {
                    @Override
                    public androidx.core.view.WindowInsetsCompat onApplyWindowInsets(
                            View view, androidx.core.view.WindowInsetsCompat insets) {
                        androidx.core.graphics.Insets b = insets.getInsets(
                                androidx.core.view.WindowInsetsCompat.Type.systemBars()
                                | androidx.core.view.WindowInsetsCompat.Type.displayCutout());
                        view.setPadding(b.left, b.top, b.right, b.bottom);
                        return androidx.core.view.WindowInsetsCompat.CONSUMED;
                    }
                });
            androidx.core.view.ViewCompat.requestApplyInsets(v);
        } catch (Throwable ignore) { }
    }

    @SuppressLint({"SetJavaScriptEnabled", "AddJavascriptInterface"})
    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);

        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);

        webView = new WebView(this);
        // ゲーム背景(水色→ピンク)の下端色。余白が黒くならないように。
        webView.setBackgroundColor(0xFFF2A0F1);

        // 📢 AdMob: WebView(可変高さ) + 最下部バナーを縦に並べる。
        //    広告SDKが使えない環境でも WebView 単独で動くようフォールバックする。
        try {
            android.widget.LinearLayout root = new android.widget.LinearLayout(this);
            root.setOrientation(android.widget.LinearLayout.VERTICAL);
            android.widget.LinearLayout.LayoutParams wvp = new android.widget.LinearLayout.LayoutParams(
                    android.widget.LinearLayout.LayoutParams.MATCH_PARENT, 0, 1f);
            root.addView(webView, wvp);
            setupNativeAd(root);
            setContentView(root);
            applySystemBarInsets(root);
        } catch (Throwable e) {
            setContentView(webView);
            applySystemBarInsets(webView);
        }

        // スマホのシステムUI(ステータスバー/ナビゲーションバー)は通常表示のまま。
        // 没入フルスクリーンは端末差で黒帯が出る不具合があったため使わない。
        // バーはゲーム配色に合わせて色付けし、明るい背景に濃いアイコンを表示する。
        try {
            androidx.core.view.WindowCompat.setDecorFitsSystemWindows(getWindow(), true);
            androidx.core.view.WindowInsetsControllerCompat c =
                    androidx.core.view.WindowCompat.getInsetsController(
                            getWindow(), getWindow().getDecorView());
            c.setAppearanceLightStatusBars(true);
            c.setAppearanceLightNavigationBars(true);
        } catch (Throwable ignore) { }

        WebSettings s = webView.getSettings();
        s.setJavaScriptEnabled(true);
        s.setDomStorageEnabled(true);
        s.setDatabaseEnabled(true);
        // 🔒 ゲームは https://appassets.androidplatform.net で配信しているので file:// への読み込みは不要
        s.setAllowFileAccess(false);
        s.setAllowContentAccess(true);
        s.setMediaPlaybackRequiresUserGesture(false);
        s.setLoadWithOverviewMode(true);
        s.setUseWideViewPort(true);
        s.setSupportZoom(false);
        s.setBuiltInZoomControls(false);
        s.setDisplayZoomControls(false);
        s.setTextZoom(100);
        s.setCacheMode(WebSettings.LOAD_DEFAULT);
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.LOLLIPOP) {
            // 🔒 https のページに http の読み込みを混ぜない (ゲームが使う通信はすべて https)
            s.setMixedContentMode(WebSettings.MIXED_CONTENT_NEVER_ALLOW);
        }

        // ★ ゲームの WebView ブロック回避フック
        s.setUserAgentString(s.getUserAgentString() + " BlockdestoryApp/1");

        // 同梱アセットを https://appassets.androidplatform.net/assets/ で配信
        assetLoader = new androidx.webkit.WebViewAssetLoader.Builder()
                .addPathHandler("/assets/",
                        new androidx.webkit.WebViewAssetLoader.AssetsPathHandler(this))
                .build();

        // 🎉 イベント告知の受信準備: チャンネル作成 + トピック購読
        DailyNotify.ensureEventChannel(this);
        // 通知 ON なら、サーバーを使わないイベント開始チェック (3時間ごと) を登録
        if (!BuildConfig.DEMO) { try { DailyNotify.rescheduleEventCheckIfEnabled(this); } catch (Throwable ignore) { } }
        // 🧪 デモ版は Firebase を使わない (イベント告知のトピック購読もしない)
        if (!BuildConfig.DEMO) {
            try {
                com.google.firebase.messaging.FirebaseMessaging.getInstance().subscribeToTopic("events");
            } catch (Throwable ignore) { }
        }

        // JS ↔ ネイティブ ブリッジ
        webView.addJavascriptInterface(new SaverBridge(), "AndroidSaver");
        webView.addJavascriptInterface(new RecorderBridge(), "AndroidRecorder");
        webView.addJavascriptInterface(new NotifyBridge(), "AndroidNotify");
        webView.addJavascriptInterface(new DeviceBridge(), "AndroidDevice");
        webView.addJavascriptInterface(new AdsBridge(), "AndroidAds");
        webView.addJavascriptInterface(new BillingBridge(), "AndroidBilling");
        // 💳 課金が有効な場合のみ BillingClient を接続する
        if (BILLING_ENABLED && !BuildConfig.DEMO) { try { setupBilling(); } catch (Throwable ignore) {} }

        webView.setWebViewClient(new WebViewClient() {
            // パソコン(デスクトップ)UIで表示する。
            // ゲームは @media (max-width:480px) でのみモバイル化するため、
            // viewport 幅を 1024 に固定 → 常にデスクトップレイアウト。
            // useWideViewPort + loadWithOverviewMode で画面幅に縮小フィットする。
            private static final String FIX_VIEWPORT =
                "(function(){var m=document.querySelector('meta[name=viewport]');" +
                "if(!m){m=document.createElement('meta');m.setAttribute('name','viewport');" +
                "(document.head||document.documentElement).appendChild(m);}" +
                "m.setAttribute('content','width=1024, user-scalable=no, viewport-fit=cover');})();";

            // html2canvas の CDN 要求を同梱アセットで置き換える (オフラインでスクショ可)
            @Override
            public WebResourceResponse shouldInterceptRequest(WebView view, WebResourceRequest request) {
                try {
                    String url = request.getUrl() != null ? request.getUrl().toString() : "";
                    // html2canvas は同梱アセットで供給 (オフラインでもスクショ可)
                    if (url.contains("html2canvas")) {
                        InputStream in = getAssets().open("html2canvas.min.js");
                        return new WebResourceResponse("application/javascript", "utf-8", in);
                    }
                    // appassets.androidplatform.net/assets/* は同梱アセットから配信
                    WebResourceResponse r = assetLoader.shouldInterceptRequest(request.getUrl());
                    if (r != null) return r;
                } catch (Exception ignore) { }
                return null; // それ以外は通常どおり (オンライン機能は維持)
            }

            // 🔒 JS ブリッジ(addJavascriptInterface)を自社オリジン以外に晒さない。
            //   メインフレームの遷移は appassets オリジンのみ許可し、それ以外は
            //   外部ブラウザで開く (Play「Sensitive JavaScript Interface」対策)。
            @Override
            public boolean shouldOverrideUrlLoading(WebView view, WebResourceRequest request) {
                try {
                    if (request == null || request.getUrl() == null) return false;
                    if (!request.isForMainFrame()) return false;
                    String url = request.getUrl().toString();
                    if (url.startsWith(APP_ORIGIN + "/")) return false;
                    Intent i = new Intent(Intent.ACTION_VIEW, request.getUrl());
                    i.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
                    startActivity(i);
                } catch (Throwable ignore) { }
                return true;
            }

            @Override
            public void onPageStarted(WebView view, String url, android.graphics.Bitmap favicon) {
                view.evaluateJavascript(FIX_VIEWPORT, null);
            }

            @Override
            public void onPageFinished(WebView view, String url) {
                view.evaluateJavascript(FIX_VIEWPORT, null);
                view.evaluateJavascript(bridgeJs(), null);
            }
        });
        // 📷 <input type="file"> (写真の背景/アプリアイコン、長分析の読み込み等) を
        //   動かすには onShowFileChooser の実装が必須。未実装だと WebView 内の
        //   ファイル選択は何も起きない (「写真ができない」原因)。
        webView.setWebChromeClient(new WebChromeClient() {
            // 🪟 WebView 標準の alert / confirm / prompt / 離脱確認ダイアログは出さない
            //   (ゲーム側で自作モーダルに置き換え済み。万一呼ばれても標準ダイアログは表示しない)
            @Override
            public boolean onJsAlert(WebView view, String url, String message, android.webkit.JsResult result) {
                result.confirm();
                toast(message);
                return true;
            }
            @Override
            public boolean onJsConfirm(WebView view, String url, String message, android.webkit.JsResult result) {
                result.cancel();
                return true;
            }
            @Override
            public boolean onJsPrompt(WebView view, String url, String message, String defaultValue, android.webkit.JsPromptResult result) {
                result.cancel();
                return true;
            }
            @Override
            public boolean onJsBeforeUnload(WebView view, String url, String message, android.webkit.JsResult result) {
                result.confirm();
                return true;
            }
            @Override
            public boolean onShowFileChooser(WebView view,
                                             ValueCallback<Uri[]> callback,
                                             FileChooserParams params) {
                if (filePathCallback != null) {
                    filePathCallback.onReceiveValue(null);
                }
                filePathCallback = callback;
                Intent intent = null;
                try {
                    intent = params.createIntent();   // accept 属性(image/* 等)を反映
                } catch (Throwable e) { intent = null; }
                if (intent == null) {
                    intent = new Intent(Intent.ACTION_GET_CONTENT);
                    intent.addCategory(Intent.CATEGORY_OPENABLE);
                    intent.setType("*/*");
                }
                try {
                    startActivityForResult(intent, REQ_FILE_CHOOSER);
                } catch (Throwable e) {
                    // 選択画面を開けなかった場合はコールバックを解放して失敗を返す
                    filePathCallback = null;
                    toast("ファイル選択を開けませんでした");
                    return false;
                }
                return true;
            }
        });

        // file:// ではなく仮想の https オリジンで読み込む (reCAPTCHA のドメイン検証用)
        webView.loadUrl(APP_ORIGIN + "/assets/game.html");
    }

    // ---- 注入する JS (ダウンロード横取り + 録画ボタンの結線) ---------------------

    private static String bridgeJs() {
        return
        "(function(){" +
        // blob:/data: の <a download> を横取りしてネイティブ保存
        "  if(!window.__dlHook){ window.__dlHook=true;" +
        "    document.addEventListener('click', function(e){" +
        "      var a=e.target;" +
        "      while(a && (!a.tagName || a.tagName.toUpperCase()!=='A')) a=a.parentElement;" +
        "      if(!a || !a.hasAttribute('download')) return;" +
        "      var href=a.getAttribute('href')||a.href||'';" +
        "      if(href.indexOf('blob:')!==0 && href.indexOf('data:')!==0) return;" +
        "      e.preventDefault(); e.stopPropagation();" +
        "      var name=a.getAttribute('download')||'download';" +
        "      fetch(href).then(function(r){return r.blob();}).then(function(blob){" +
        "        var fr=new FileReader();" +
        "        fr.onload=function(){ var res=String(fr.result); var c=res.indexOf(',');" +
        "          var meta=res.substring(5,c); var b64=res.substring(c+1);" +
        "          var mime=(meta.split(';')[0])||'application/octet-stream';" +
        "          try{ AndroidSaver.saveBase64(name, mime, b64); }catch(err){} };" +
        "        fr.readAsDataURL(blob);" +
        "      }).catch(function(){});" +
        "    }, true);" +
        "  }" +
        // 🎥 録画ボタンは自作キャプチャ(WebViewRecorder)へ結線しない。
        //    端末により映像が乱れるため、HTML 側で「端末標準の画面録画」を案内する
        //    実装(window.toggleRecording)をそのまま使う。
        "})();";
    }

    void setRecordUi(final boolean on) {
        recording = on;
        runOnUiThread(new Runnable() {
            @Override public void run() {
                if (webView != null) {
                    webView.evaluateJavascript("window.__setRecUI && window.__setRecUI(" + on + ");", null);
                }
            }
        });
    }

    // ---- 📢 AdMob ネイティブアドバンス広告 -------------------------------------
    //   WebView 最下部に、自前レイアウトのコンパクトなネイティブ広告を表示する。
    //   [広告バッジ] [アイコン] [見出し/本文] [CTAボタン] を横並びで描画。
    //   AdMob ポリシー準拠のため NativeAdView に各アセットを登録する。

    private void setupNativeAd(android.widget.LinearLayout root) {
        try {
            com.google.android.gms.ads.MobileAds.initialize(this,
                    new com.google.android.gms.ads.initialization.OnInitializationCompleteListener() {
                        @Override
                        public void onInitializationComplete(
                                com.google.android.gms.ads.initialization.InitializationStatus s) { }
                    });
            // 広告を差し込むコンテナ。読み込み完了までは空(高さ0相当)。
            adContainer = new android.widget.LinearLayout(this);
            adContainer.setOrientation(android.widget.LinearLayout.VERTICAL);
            adContainer.setGravity(android.view.Gravity.CENTER_HORIZONTAL);
            adContainer.setBackgroundColor(0xFF101010);
            root.addView(adContainer, new android.widget.LinearLayout.LayoutParams(
                    android.widget.LinearLayout.LayoutParams.MATCH_PARENT,
                    android.widget.LinearLayout.LayoutParams.WRAP_CONTENT));

            com.google.android.gms.ads.AdLoader adLoader =
                new com.google.android.gms.ads.AdLoader.Builder(this, ADMOB_NATIVE_UNIT)
                    .forNativeAd(new com.google.android.gms.ads.nativead.NativeAd.OnNativeAdLoadedListener() {
                        @Override
                        public void onNativeAdLoaded(com.google.android.gms.ads.nativead.NativeAd ad) {
                            // Activity 破棄後に届いたら破棄する。
                            if (isFinishing() || isDestroyed()) { ad.destroy(); return; }
                            if (nativeAd != null) { try { nativeAd.destroy(); } catch (Throwable ig) {} }
                            nativeAd = ad;
                            try {
                                android.view.View v = buildNativeAdView(ad);
                                if (adContainer != null) {
                                    adContainer.removeAllViews();
                                    adContainer.addView(v);
                                }
                            } catch (Throwable ig) { }
                        }
                    })
                    .withAdListener(new com.google.android.gms.ads.AdListener() {
                        @Override
                        public void onAdFailedToLoad(com.google.android.gms.ads.LoadAdError e) {
                            // 読み込み失敗時はコンテナを空のままにして場所を取らない。
                            if (adContainer != null) adContainer.removeAllViews();
                        }
                    })
                    .build();
            adLoader.loadAd(new com.google.android.gms.ads.AdRequest.Builder().build());
        } catch (Throwable e) {
            adContainer = null;
        }
    }

    // NativeAd から、コンパクトな横並びの NativeAdView を組み立てる。
    private android.view.View buildNativeAdView(com.google.android.gms.ads.nativead.NativeAd ad) {
        float d = getResources().getDisplayMetrics().density;
        com.google.android.gms.ads.nativead.NativeAdView adView =
                new com.google.android.gms.ads.nativead.NativeAdView(this);
        adView.setBackgroundColor(0xFF101010);

        android.widget.LinearLayout row = new android.widget.LinearLayout(this);
        row.setOrientation(android.widget.LinearLayout.HORIZONTAL);
        row.setGravity(android.view.Gravity.CENTER_VERTICAL);
        int pad = (int)(6 * d);
        row.setPadding(pad, pad, pad, pad);
        adView.addView(row, new android.widget.FrameLayout.LayoutParams(
                android.widget.FrameLayout.LayoutParams.MATCH_PARENT,
                android.widget.FrameLayout.LayoutParams.WRAP_CONTENT));

        // 「広告」バッジ (ポリシーで必須の表示)
        android.widget.TextView badge = new android.widget.TextView(this);
        badge.setText("広告");
        badge.setTextColor(0xFF101010);
        badge.setBackgroundColor(0xFFF4C300);
        badge.setTextSize(9f);
        int bp = (int)(3 * d);
        badge.setPadding(bp, (int)(1*d), bp, (int)(1*d));
        row.addView(badge, new android.widget.LinearLayout.LayoutParams(
                android.widget.LinearLayout.LayoutParams.WRAP_CONTENT,
                android.widget.LinearLayout.LayoutParams.WRAP_CONTENT));

        // アイコン
        android.widget.ImageView icon = new android.widget.ImageView(this);
        int iconSz = (int)(38 * d);
        android.widget.LinearLayout.LayoutParams iconLp =
                new android.widget.LinearLayout.LayoutParams(iconSz, iconSz);
        iconLp.leftMargin = (int)(6 * d);
        row.addView(icon, iconLp);
        if (ad.getIcon() != null && ad.getIcon().getDrawable() != null) {
            icon.setImageDrawable(ad.getIcon().getDrawable());
            icon.setVisibility(View.VISIBLE);
        } else {
            icon.setVisibility(View.GONE);
        }
        adView.setIconView(icon);

        // 見出し + 本文 (縦積み、可変幅)
        android.widget.LinearLayout textCol = new android.widget.LinearLayout(this);
        textCol.setOrientation(android.widget.LinearLayout.VERTICAL);
        android.widget.LinearLayout.LayoutParams textLp =
                new android.widget.LinearLayout.LayoutParams(0,
                        android.widget.LinearLayout.LayoutParams.WRAP_CONTENT, 1f);
        textLp.leftMargin = (int)(6 * d);
        textLp.rightMargin = (int)(6 * d);
        row.addView(textCol, textLp);

        android.widget.TextView headline = new android.widget.TextView(this);
        headline.setText(ad.getHeadline() != null ? ad.getHeadline() : "");
        headline.setTextColor(0xFFFFFFFF);
        headline.setTextSize(13f);
        headline.setMaxLines(1);
        headline.setEllipsize(android.text.TextUtils.TruncateAt.END);
        headline.setTypeface(headline.getTypeface(), android.graphics.Typeface.BOLD);
        textCol.addView(headline);
        adView.setHeadlineView(headline);

        if (ad.getBody() != null && ad.getBody().length() > 0) {
            android.widget.TextView body = new android.widget.TextView(this);
            body.setText(ad.getBody());
            body.setTextColor(0xFFBBBBBB);
            body.setTextSize(11f);
            body.setMaxLines(1);
            body.setEllipsize(android.text.TextUtils.TruncateAt.END);
            textCol.addView(body);
            adView.setBodyView(body);
        }

        // CTA ボタン
        if (ad.getCallToAction() != null && ad.getCallToAction().length() > 0) {
            android.widget.Button cta = new android.widget.Button(this);
            cta.setText(ad.getCallToAction());
            cta.setAllCaps(false);
            cta.setTextColor(0xFFFFFFFF);
            cta.setBackgroundColor(0xFF2E7D32);
            cta.setTextSize(12f);
            int cp = (int)(8 * d);
            cta.setPadding(cp, (int)(4*d), cp, (int)(4*d));
            cta.setMinWidth(0); cta.setMinHeight(0);
            cta.setStateListAnimator(null);
            android.widget.LinearLayout.LayoutParams ctaLp =
                    new android.widget.LinearLayout.LayoutParams(
                            android.widget.LinearLayout.LayoutParams.WRAP_CONTENT,
                            android.widget.LinearLayout.LayoutParams.WRAP_CONTENT);
            row.addView(cta, ctaLp);
            adView.setCallToActionView(cta);
        }

        // 全アセットを登録し終えてから NativeAd をバインドする。
        adView.setNativeAd(ad);
        return adView;
    }

    // ---- JS ブリッジ: 広告のON/OFF (プレミアム=広告非表示 と連動) --------------
    private class AdsBridge {
        // ゲーム側から isPremiumActive() 等に応じて呼ぶ。false でバナーを隠す。
        @JavascriptInterface
        public void setAdsEnabled(final boolean enabled) {
            runOnUiThread(new Runnable() {
                @Override public void run() {
                    if (adContainer != null) {
                        adContainer.setVisibility(enabled ? View.VISIBLE : View.GONE);
                    }
                }
            });
        }
        @JavascriptInterface
        public boolean isSupported() { return adContainer != null; }
    }

    // ---- 💳 Google Play 課金 (アプリ内課金) ------------------------------------
    //   既定は無効 (BILLING_ENABLED=false)。有効化すると BillingClient を接続し、
    //   ゲーム側の startPurchase() が AndroidBilling.purchase(sku) を呼ぶ。
    //   購入成功で消費型は consume、定期購入は acknowledge し、JS の
    //   window._onBillingPurchase(productId) を呼んで特典を付与する。

    private final com.android.billingclient.api.PurchasesUpdatedListener purchasesUpdatedListener =
        new com.android.billingclient.api.PurchasesUpdatedListener() {
            @Override
            public void onPurchasesUpdated(com.android.billingclient.api.BillingResult billingResult,
                                           java.util.List<com.android.billingclient.api.Purchase> purchases) {
                if (billingResult.getResponseCode() == com.android.billingclient.api.BillingClient.BillingResponseCode.OK
                        && purchases != null) {
                    for (com.android.billingclient.api.Purchase p : purchases) handlePurchase(p);
                }
            }
        };

    private void setupBilling() {
        billingClient = com.android.billingclient.api.BillingClient.newBuilder(this)
            .setListener(purchasesUpdatedListener)
            .enablePendingPurchases(
                com.android.billingclient.api.PendingPurchasesParams.newBuilder()
                    .enableOneTimeProducts().build())
            .build();
        billingClient.startConnection(new com.android.billingclient.api.BillingClientStateListener() {
            @Override
            public void onBillingSetupFinished(com.android.billingclient.api.BillingResult r) {
                billingReady = (r.getResponseCode()
                        == com.android.billingclient.api.BillingClient.BillingResponseCode.OK);
                if (billingReady) queryExistingPurchases();
            }
            @Override public void onBillingServiceDisconnected() { billingReady = false; }
        });
    }

    // 起動時 (とゲームの準備ができた時): 持っている購入を確認してゲームに知らせる。
    //   ・SUBS : 加入中の月額プレミアム (ゲーム側は同じ購入を二重に付与しない)
    //   ・INAPP: まだ消費していない💎など = 保留中(コンビニ払い等)が完了した分や、付与の途中で落ちた分
    private void queryExistingPurchases() {
        if (billingClient == null || !billingReady) return;
        final String[] types = {
            com.android.billingclient.api.BillingClient.ProductType.SUBS,
            com.android.billingclient.api.BillingClient.ProductType.INAPP };
        for (String type : types) {
            try {
                billingClient.queryPurchasesAsync(
                    com.android.billingclient.api.QueryPurchasesParams.newBuilder().setProductType(type).build(),
                    new com.android.billingclient.api.PurchasesResponseListener() {
                        @Override
                        public void onQueryPurchasesResponse(com.android.billingclient.api.BillingResult r,
                                                             java.util.List<com.android.billingclient.api.Purchase> purchases) {
                            if (purchases != null) for (com.android.billingclient.api.Purchase p : purchases) handlePurchase(p);
                        }
                    });
            } catch (Throwable ignore) {}
        }
    }

    // 商品IDから ProductDetails を取得して購入フローを起動 (INAPP→無ければSUBS)
    private void queryAndLaunch(final String productId) {
        if (!BILLING_ENABLED || billingClient == null || !billingReady) return;
        queryProduct(productId, com.android.billingclient.api.BillingClient.ProductType.INAPP, new Runnable() {
            @Override public void run() {
                queryProduct(productId, com.android.billingclient.api.BillingClient.ProductType.SUBS, null);
            }
        });
    }

    private void queryProduct(final String productId, final String type, final Runnable onNotFound) {
        com.android.billingclient.api.QueryProductDetailsParams.Product product =
            com.android.billingclient.api.QueryProductDetailsParams.Product.newBuilder()
                .setProductId(productId).setProductType(type).build();
        com.android.billingclient.api.QueryProductDetailsParams params =
            com.android.billingclient.api.QueryProductDetailsParams.newBuilder()
                .setProductList(java.util.Collections.singletonList(product)).build();
        billingClient.queryProductDetailsAsync(params,
            new com.android.billingclient.api.ProductDetailsResponseListener() {
                @Override
                public void onProductDetailsResponse(com.android.billingclient.api.BillingResult billingResult,
                                                     com.android.billingclient.api.QueryProductDetailsResult result) {
                    // 💳 Billing Library 8: 結果は QueryProductDetailsResult で返る
                    java.util.List<com.android.billingclient.api.ProductDetails> list =
                        (result != null) ? result.getProductDetailsList() : null;
                    if (billingResult.getResponseCode()
                            == com.android.billingclient.api.BillingClient.BillingResponseCode.OK
                            && list != null && !list.isEmpty()) {
                        launchFlow(list.get(0), type);
                    } else if (onNotFound != null) {
                        onNotFound.run();
                    }
                }
            });
    }

    private void launchFlow(final com.android.billingclient.api.ProductDetails pd, final String type) {
        final com.android.billingclient.api.BillingFlowParams.ProductDetailsParams.Builder b =
            com.android.billingclient.api.BillingFlowParams.ProductDetailsParams.newBuilder().setProductDetails(pd);
        if (com.android.billingclient.api.BillingClient.ProductType.SUBS.equals(type)) {
            java.util.List<com.android.billingclient.api.ProductDetails.SubscriptionOfferDetails> offers =
                pd.getSubscriptionOfferDetails();
            if (offers != null && !offers.isEmpty()) b.setOfferToken(offers.get(0).getOfferToken());
        }
        final com.android.billingclient.api.BillingFlowParams flowParams =
            com.android.billingclient.api.BillingFlowParams.newBuilder()
                .setProductDetailsParamsList(java.util.Collections.singletonList(b.build())).build();
        runOnUiThread(new Runnable() {
            @Override public void run() {
                try { billingClient.launchBillingFlow(MainActivity.this, flowParams); } catch (Throwable ignore) {}
            }
        });
    }

    // 購入をゲームに知らせるだけ。消費 (consume) / 承認 (acknowledge) は、ゲームが特典を付与し終えてから
    //   AndroidBilling.finish(token, consume) で行う → 付与に失敗した購入は次の起動でもう一度届く。
    private void handlePurchase(final com.android.billingclient.api.Purchase purchase) {
        if (purchase.getPurchaseState() != com.android.billingclient.api.Purchase.PurchaseState.PURCHASED) return;
        synchronized (knownPurchases) { knownPurchases.put(purchase.getPurchaseToken(), purchase); }
        if (!billingJsReady) {
            synchronized (pendingJsPurchases) { pendingJsPurchases.add(purchase); }
            return;
        }
        notifyJsPurchase(purchase);
    }

    // window._onBillingPurchase(商品ID, { token, orderId, time, acknowledged }) を呼ぶ
    private void notifyJsPurchase(final com.android.billingclient.api.Purchase purchase) {
        if (webView == null) return;
        String info;
        try {
            org.json.JSONObject o = new org.json.JSONObject();
            o.put("token", purchase.getPurchaseToken());
            o.put("orderId", purchase.getOrderId() == null ? "" : purchase.getOrderId());
            o.put("time", purchase.getPurchaseTime());
            o.put("acknowledged", purchase.isAcknowledged());
            info = o.toString();
        } catch (Throwable e) { info = "{}"; }
        for (String p : purchase.getProducts()) {
            final String js = "window._onBillingPurchase && window._onBillingPurchase("
                + org.json.JSONObject.quote(p) + "," + info + ")";
            runOnUiThread(new Runnable() {
                @Override public void run() {
                    try { if (webView != null) webView.evaluateJavascript(js, null); } catch (Throwable ignore) {}
                }
            });
        }
    }

    // 特典を付与し終えた購入を消費 (💎など) / 承認 (月額・1回限りの商品) する
    private void finishPurchase(String token, boolean consume) {
        if (billingClient == null || token == null) return;
        com.android.billingclient.api.Purchase pu;
        synchronized (knownPurchases) { pu = knownPurchases.get(token); }
        if (pu == null) return;   // アプリ自身が通知した購入だけ (ページ内の他のスクリプトから勝手に消費させない)
        if (consume) {
            billingClient.consumeAsync(
                com.android.billingclient.api.ConsumeParams.newBuilder().setPurchaseToken(token).build(),
                new com.android.billingclient.api.ConsumeResponseListener() {
                    @Override public void onConsumeResponse(com.android.billingclient.api.BillingResult r, String t) {}
                });
        } else if (!pu.isAcknowledged()) {
            billingClient.acknowledgePurchase(
                com.android.billingclient.api.AcknowledgePurchaseParams.newBuilder().setPurchaseToken(token).build(),
                new com.android.billingclient.api.AcknowledgePurchaseResponseListener() {
                    @Override public void onAcknowledgePurchaseResponse(com.android.billingclient.api.BillingResult r) {}
                });
        }
    }

    // ---- JS ブリッジ: 課金 -----------------------------------------------------
    private class BillingBridge {
        // ゲーム側 startPurchase() が呼ぶ。有効かつ接続済みなら true。
        @JavascriptInterface
        public boolean isEnabled() { return BILLING_ENABLED && billingReady; }
        // 指定した商品ID (=SKU) の購入フローを起動する
        @JavascriptInterface
        public void purchase(final String productId) {
            if (!BILLING_ENABLED || productId == null || productId.length() == 0) return;
            runOnUiThread(new Runnable() {
                @Override public void run() { try { queryAndLaunch(productId); } catch (Throwable ignore) {} }
            });
        }
        // ゲームの準備ができた: 溜めていた購入を渡し、持っている購入をもう一度確認する
        @JavascriptInterface
        public void ready() {
            billingJsReady = true;
            java.util.List<com.android.billingclient.api.Purchase> q;
            synchronized (pendingJsPurchases) { q = new java.util.ArrayList<>(pendingJsPurchases); pendingJsPurchases.clear(); }
            for (com.android.billingclient.api.Purchase p : q) notifyJsPurchase(p);
            runOnUiThread(new Runnable() {
                @Override public void run() { try { queryExistingPurchases(); } catch (Throwable ignore) {} }
            });
        }
        // 特典を付与し終えた: consume=true で消費 (💎・VSパス・支援)、false で承認 (月額・追加要素パック)
        @JavascriptInterface
        public void finish(final String token, final boolean consume) {
            runOnUiThread(new Runnable() {
                @Override public void run() { try { finishPurchase(token, consume); } catch (Throwable ignore) {} }
            });
        }
    }

    // ---- JS ブリッジ: ファイル保存 --------------------------------------------

    private class SaverBridge {
        @JavascriptInterface
        public void saveBase64(final String name, final String mime, final String b64) {
            new Thread(new Runnable() {
                @Override public void run() {
                    try {
                        byte[] data = Base64.decode(b64, Base64.DEFAULT);
                        Uri uri = MediaSaver.save(MainActivity.this, name, mime, data);
                        toast(uri != null ? "保存しました: " + name : "保存に失敗しました");
                    } catch (Exception e) {
                        toast("保存に失敗しました");
                    }
                }
            }).start();
        }
    }

    // ---- JS ブリッジ: 画面録画 (WebView 直接キャプチャ / 許可・選択画面なし) ----

    private class RecorderBridge {
        @JavascriptInterface
        public boolean isRecording() { return recording; }

        @JavascriptInterface
        public void start() {
            runOnUiThread(new Runnable() {
                @Override public void run() { startWebRecording(); }
            });
        }

        @JavascriptInterface
        public void stop() {
            runOnUiThread(new Runnable() {
                @Override public void run() { stopWebRecording(); }
            });
        }
    }

    private void startWebRecording() {
        if (recording || webRecorder != null) return;
        try {
            File tmp = new File(getExternalFilesDir(null), "rec_tmp.mp4");
            if (tmp.exists()) tmp.delete();
            webRecorder = new WebViewRecorder(this, webView, tmp);
            if (webRecorder.start()) {
                setRecordUi(true);
                toast("録画を開始しました");
            } else {
                webRecorder = null;
                toast("録画を開始できませんでした");
            }
        } catch (Throwable e) {
            webRecorder = null;
            toast("録画を開始できませんでした");
        }
    }

    private void stopWebRecording() {
        final WebViewRecorder rec = webRecorder;
        webRecorder = null;
        setRecordUi(false);
        if (rec == null) return;
        rec.stop(new WebViewRecorder.DoneCallback() {
            @Override public void onDone(boolean ok, File file) {
                if (ok && file != null) {
                    String name = "blockdestory_rec_" +
                            new java.text.SimpleDateFormat("yyyyMMdd_HHmmss", java.util.Locale.US)
                                    .format(new java.util.Date()) + ".mp4";
                    android.net.Uri u = MediaSaver.saveFile(MainActivity.this, file, name, "video/mp4");
                    toast(u != null ? "録画を保存しました: " + name : "録画の保存に失敗しました");
                } else {
                    toast("録画の保存に失敗しました");
                }
            }
        });
    }

    // ---- JS ブリッジ: 端末固有ID (同じ実機を安定して識別) --------------------

    private class DeviceBridge {
        // ANDROID_ID: 端末+アプリ署名鍵ごとに安定。再インストールやデータ消去、
        // WebView の読み込みオリジン変更 (file:// ↔ appassets) でも変わらない。
        @JavascriptInterface
        @SuppressLint("HardwareIds")
        public String getId() {
            try {
                String id = android.provider.Settings.Secure.getString(
                        getContentResolver(), android.provider.Settings.Secure.ANDROID_ID);
                return id != null ? id : "";
            } catch (Exception e) {
                return "";
            }
        }

        // 🔞 アプリのインストール日時 (ミリ秒)。「18歳以上」をオンにできるのはインストールから1ヶ月以上。
        //   OS の記録なのでアプリのデータ消去では変わらない (再インストールすると新しい日時になる)。
        @JavascriptInterface
        public double getFirstInstallTime() {
            try {
                return (double) getPackageManager().getPackageInfo(getPackageName(), 0).firstInstallTime;
            } catch (Exception e) {
                return 0;
            }
        }

        // 🛒 決済ページを「外部ブラウザ」で開く。
        //   アプリ内 WebView のオリジン (appassets.androidplatform.net) は Paddle の
        //   承認ドメインにできないため、承認済みの配布サイト上の決済ページを
        //   端末の既定ブラウザで開く。付与は Webhook→Firestore→onSnapshot でアプリに
        //   自動反映されるので、ブラウザ側からアプリへ値を返す必要はない。
        //   安全のため http/https のみ許可する。
        @JavascriptInterface
        public void openExternal(final String url) {
            if (url == null) return;
            final String u = url.trim();
            if (!(u.startsWith("https://") || u.startsWith("http://"))) return;
            runOnUiThread(new Runnable() {
                @Override public void run() {
                    try {
                        Intent i = new Intent(Intent.ACTION_VIEW, Uri.parse(u));
                        i.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
                        startActivity(i);
                    } catch (Throwable e) {
                        toast("ブラウザを開けませんでした");
                    }
                }
            });
        }

        // 🎨 アプリアイコン切替: activity-alias を有効/無効にして起動アイコンを変更する。
        //   キー: default / neon / dark / sakura
        private final String[] ICON_KEYS    = { "default", "neon", "dark", "sakura" };
        private final String[] ICON_SUFFIX  = { "Default", "Neon", "Dark", "Sakura" };

        @JavascriptInterface
        public String getAppIcon() {
            try {
                android.content.pm.PackageManager pm = getPackageManager();
                String pkg = getPackageName();
                for (int i = 0; i < ICON_KEYS.length; i++) {
                    android.content.ComponentName cn = new android.content.ComponentName(
                            pkg, pkg + ".MainActivity" + ICON_SUFFIX[i]);
                    int st = pm.getComponentEnabledSetting(cn);
                    if (st == android.content.pm.PackageManager.COMPONENT_ENABLED_STATE_ENABLED) {
                        return ICON_KEYS[i];
                    }
                }
            } catch (Throwable e) { /* ignore */ }
            return "default"; // まだ明示切替していない = マニフェスト既定(Default)
        }

        @JavascriptInterface
        public void setAppIcon(final String key) {
            if (key == null) return;
            runOnUiThread(new Runnable() {
                @Override public void run() {
                    try {
                        int target = -1;
                        for (int i = 0; i < ICON_KEYS.length; i++) {
                            if (ICON_KEYS[i].equals(key)) { target = i; break; }
                        }
                        if (target < 0) return;
                        android.content.pm.PackageManager pm = getPackageManager();
                        String pkg = getPackageName();
                        // 先に対象を有効化 → 他を無効化 (起動エントリが一瞬0にならないように)
                        for (int i = 0; i < ICON_SUFFIX.length; i++) {
                            android.content.ComponentName cn = new android.content.ComponentName(
                                    pkg, pkg + ".MainActivity" + ICON_SUFFIX[i]);
                            int desired = (i == target)
                                    ? android.content.pm.PackageManager.COMPONENT_ENABLED_STATE_ENABLED
                                    : android.content.pm.PackageManager.COMPONENT_ENABLED_STATE_DISABLED;
                            pm.setComponentEnabledSetting(cn, desired,
                                    android.content.pm.PackageManager.DONT_KILL_APP);
                        }
                    } catch (Throwable e) {
                        toast("アイコン変更に失敗しました");
                    }
                }
            });
        }

        // 📷 写真アイコン: 起動アイコンそのものは (Android の仕様上) 実行時の任意画像に
        //   できないため、写真を丸ごとアイコンにした「ホーム画面ショートカット」を
        //   ピン留めする。dataUrl は "data:image/png;base64,..." 形式。
        @JavascriptInterface
        public void setPhotoIconShortcut(final String dataUrl) {
            if (dataUrl == null) return;
            runOnUiThread(new Runnable() {
                @Override public void run() {
                    try {
                        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.O) {
                            toast("この端末では写真アイコンに対応していません");
                            return;
                        }
                        android.content.pm.ShortcutManager sm =
                                (android.content.pm.ShortcutManager) getSystemService(android.content.pm.ShortcutManager.class);
                        if (sm == null || !sm.isRequestPinShortcutSupported()) {
                            toast("この端末ではホーム画面へのピン留めに対応していません");
                            return;
                        }
                        String b64 = dataUrl;
                        int comma = b64.indexOf(',');
                        if (comma >= 0) b64 = b64.substring(comma + 1);
                        byte[] bytes = Base64.decode(b64, Base64.DEFAULT);
                        android.graphics.Bitmap bmp =
                                android.graphics.BitmapFactory.decodeByteArray(bytes, 0, bytes.length);
                        if (bmp == null) { toast("画像の読み込みに失敗しました"); return; }
                        android.graphics.drawable.Icon icon =
                                android.graphics.drawable.Icon.createWithBitmap(bmp);
                        Intent launch = new Intent(MainActivity.this, MainActivity.class);
                        launch.setAction(Intent.ACTION_MAIN);
                        launch.addCategory(Intent.CATEGORY_LAUNCHER);
                        String label = getString(R.string.app_name);
                        android.content.pm.ShortcutInfo info =
                                new android.content.pm.ShortcutInfo.Builder(MainActivity.this, "bd_photo_icon")
                                        .setShortLabel(label)
                                        .setLongLabel(label)
                                        .setIcon(icon)
                                        .setIntent(launch)
                                        .build();
                        sm.requestPinShortcut(info, null);
                    } catch (Throwable e) {
                        toast("写真アイコンの追加に失敗しました");
                    }
                }
            });
        }

        // 🚪 アプリ自体を終了する (設定の「アプリを終了」ボタン用)。
        //   タスク内の全アクティビティを閉じてプロセスを終える。
        @JavascriptInterface
        public void exitApp() {
            runOnUiThread(new Runnable() {
                @Override public void run() {
                    try {
                        finishAffinity();
                    } catch (Throwable e) { /* ignore */ }
                    // WebView 等が残らないよう明示的にプロセスを終了
                    new android.os.Handler(getMainLooper()).postDelayed(new Runnable() {
                        @Override public void run() { System.exit(0); }
                    }, 120);
                }
            });
        }
    }

    // ---- JS ブリッジ: デイリーボーナス通知 -----------------------------------

    private class NotifyBridge {
        @JavascriptInterface
        public boolean isSupported() { return true; }

        @JavascriptInterface
        public boolean hasPermission() { return DailyNotify.hasPermission(MainActivity.this); }

        @JavascriptInterface
        public boolean requestPermission() {
            if (DailyNotify.hasPermission(MainActivity.this)) return true;
            runOnUiThread(new Runnable() {
                @Override public void run() {
                    if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
                        requestPermissions(
                                new String[]{ android.Manifest.permission.POST_NOTIFICATIONS },
                                REQ_NOTIF_PERM);
                    }
                }
            });
            return DailyNotify.hasPermission(MainActivity.this);
        }

        @JavascriptInterface
        public void scheduleDaily(int hour, int min) {
            DailyNotify.schedule(MainActivity.this, hour, min);
        }

        @JavascriptInterface
        public void cancel() { DailyNotify.cancel(MainActivity.this); }

        @JavascriptInterface
        public void notifyNow(String title, String body) {
            DailyNotify.post(MainActivity.this, title, body);
        }
    }

    @Override
    public void onRequestPermissionsResult(int requestCode, String[] permissions, int[] grantResults) {
        super.onRequestPermissionsResult(requestCode, permissions, grantResults);
        if (requestCode == REQ_NOTIF_PERM && webView != null) {
            // 許可結果を受けてゲーム側UIを再同期し、有効なら通知を再スケジュール
            webView.evaluateJavascript(
                    "try{ if(typeof syncNotifyUI==='function') syncNotifyUI();" +
                    " if(typeof scheduleDailyNotify==='function') scheduleDailyNotify(); }catch(e){}", null);
        }
    }

    // 📷 <input type="file"> の選択結果を WebView に返す。
    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        if (requestCode == REQ_FILE_CHOOSER) {
            if (filePathCallback == null) return;
            Uri[] results = null;
            try {
                if (resultCode == RESULT_OK && data != null) {
                    results = WebChromeClient.FileChooserParams.parseResult(resultCode, data);
                }
            } catch (Throwable e) { results = null; }
            filePathCallback.onReceiveValue(results);   // null = キャンセル扱い
            filePathCallback = null;
        }
    }

    // 🪟 お知らせはゲームの自作モーダル (appAlert) で出す。Android 標準のトースト / ダイアログは使わない。
    void toast(final String msg) {
        runOnUiThread(new Runnable() {
            @Override public void run() {
                try {
                    if (webView == null) return;
                    String q = org.json.JSONObject.quote(msg == null ? "" : msg);
                    webView.evaluateJavascript(
                        "(function(m){try{if(typeof window.appAlert==='function'){window.appAlert(m,{icon:'📱'});}else{console.log('[notice]',m);}}catch(e){}})(" + q + ");",
                        null);
                } catch (Throwable ignore) {}
            }
        });
    }

    // ---- 没入フルスクリーン ----------------------------------------------------

    // ---- ライフサイクル --------------------------------------------------------

    @Override
    protected void onPause() {
        super.onPause();
        // バックグラウンドに移ったら録画を止めて保存する
        if (recording || webRecorder != null) stopWebRecording();
        if (webView != null) webView.onPause();
    }

    @Override
    protected void onResume() {
        super.onResume();
        if (webView != null) webView.onResume();
    }

    @Override
    public void onBackPressed() {
        // 🔙 物理戻るボタン: すぐに閉じず、ゲーム内の「ゲームを終了しますか？」確認を表示する。
        //   __bdBackPressed() があれば true を返し (確認表示)、そのままアプリは閉じない。
        //   「はい」を押すと game.html が AndroidDevice.exitApp() を呼んで終了する。
        //   ページ側にハンドラが無い(古い版など)場合のみ従来どおり閉じる。
        if (webView != null) {
            webView.evaluateJavascript(
                "(function(){try{if(window.__bdBackPressed){window.__bdBackPressed();return true;}}catch(e){}return false;})()",
                new android.webkit.ValueCallback<String>() {
                    @Override public void onReceiveValue(String v) {
                        if (!"true".equals(v)) { finish(); }
                    }
                });
        } else {
            super.onBackPressed();
        }
    }

    @Override
    protected void onDestroy() {
        if (nativeAd != null) { try { nativeAd.destroy(); } catch (Throwable ignore) {} nativeAd = null; }
        if (billingClient != null) { try { billingClient.endConnection(); } catch (Throwable ignore) {} billingClient = null; }
        if (webView != null) {
            webView.destroy();
            webView = null;
        }
        super.onDestroy();
    }
}
