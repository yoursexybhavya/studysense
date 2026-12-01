package com.studysense.app;

import android.annotation.SuppressLint;
import android.app.Activity;
import android.app.AlertDialog;
import android.content.Intent;
import android.content.pm.PackageInfo;
import android.graphics.Color;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.provider.Settings;
import android.webkit.JavascriptInterface;
import android.webkit.WebChromeClient;
import android.webkit.WebSettings;
import android.webkit.WebView;
import android.webkit.WebViewClient;
import java.io.BufferedInputStream;
import java.io.BufferedReader;
import java.io.File;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.net.HttpURLConnection;
import java.net.URL;
import java.nio.charset.StandardCharsets;
import org.json.JSONArray;
import org.json.JSONObject;

public class MainActivity extends Activity {
    private static final String VERCEL_VERSION_URL = "https://studysense-eight.vercel.app/version.json";
    private static final String GITHUB_RELEASES_URL = "https://api.github.com/repos/yoursexybhavya/studysense/releases/latest";
    private static final String FILEPROVIDER_AUTHORITY = "com.studysense.app.fileprovider";
    private static final int REQ_INSTALL_PERMISSION = 1004;

    private WebView webView;
    private String pendingApkUrl = null;
    private volatile boolean updateCheckInFlight = false;

    @SuppressLint("SetJavaScriptEnabled")
    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);

        webView = new WebView(this);
        webView.setBackgroundColor(Color.parseColor("#0b0f19"));
        setContentView(webView);

        WebSettings settings = webView.getSettings();
        settings.setJavaScriptEnabled(true);
        settings.setDomStorageEnabled(true);
        settings.setDatabaseEnabled(true);
        settings.setAllowFileAccess(true);
        settings.setAllowContentAccess(true);
        settings.setAllowFileAccessFromFileURLs(true);
        settings.setAllowUniversalAccessFromFileURLs(true);
        settings.setMediaPlaybackRequiresUserGesture(false);
        settings.setMixedContentMode(WebSettings.MIXED_CONTENT_ALWAYS_ALLOW);
        settings.setUserAgentString(settings.getUserAgentString() + " StudySenseAndroid");

        webView.addJavascriptInterface(new StudySenseNativeBridge(), "StudySenseNative");
        webView.setWebViewClient(new WebViewClient());
        webView.setWebChromeClient(new WebChromeClient());
        webView.loadUrl("file:///android_asset/index.html");

        webView.postDelayed(() -> runUpdateCheck(true), 2500);
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        if (requestCode == REQ_INSTALL_PERMISSION && pendingApkUrl != null) {
            String urlToInstall = pendingApkUrl;
            pendingApkUrl = null;
            if (Build.VERSION.SDK_INT < Build.VERSION_CODES.O || getPackageManager().canRequestPackageInstalls()) {
                downloadAndInstallApk(urlToInstall);
            } else {
                notifyWebToast("Enable 'Allow from this source' to auto-install updates", true);
            }
        }
    }

    @Override
    public void onBackPressed() {
        if (webView != null && webView.canGoBack()) {
            webView.goBack();
        } else {
            super.onBackPressed();
        }
    }

    private class StudySenseNativeBridge {
        @JavascriptInterface
        public void checkForUpdates() {
            runUpdateCheck(false);
        }

        @JavascriptInterface
        public int getVersionCode() {
            return getInstalledVersionCode();
        }

        @JavascriptInterface
        public String getVersionName() {
            return getInstalledVersionName();
        }
    }

    private int getInstalledVersionCode() {
        try {
            PackageInfo info = getPackageManager().getPackageInfo(getPackageName(), 0);
            return info.versionCode;
        } catch (Exception e) {
            return 2;
        }
    }

    private String getInstalledVersionName() {
        try {
            PackageInfo info = getPackageManager().getPackageInfo(getPackageName(), 0);
            return info.versionName != null ? info.versionName : "1.2.1";
        } catch (Exception e) {
            return "1.2.1";
        }
    }

    private void runUpdateCheck(final boolean silent) {
        if (updateCheckInFlight) return;
        updateCheckInFlight = true;

        new Thread(() -> {
            try {
                UpdateMetadata meta = fetchUpdateMetadata();
                if (meta == null || meta.apkUrl == null || !meta.apkUrl.startsWith("https://")) {
                    if (!silent) {
                        notifyWebToast("Could not reach update feed right now", true);
                    }
                    return;
                }

                int currentCode = getInstalledVersionCode();
                String currentName = getInstalledVersionName();
                boolean isNewer = meta.versionCode > currentCode || compareSemver(meta.versionName, currentName) > 0;

                if (isNewer) {
                    runOnUiThread(() -> showUpdateDialog(meta));
                } else if (!silent) {
                    notifyWebToast("You are on the latest version (" + currentName + ")", false);
                }
            } finally {
                updateCheckInFlight = false;
            }
        }).start();
    }

    private UpdateMetadata fetchUpdateMetadata() {
        UpdateMetadata primary = fetchFromVercelFeed();
        if (primary != null && primary.apkUrl != null && !primary.apkUrl.isEmpty()) {
            return primary;
        }
        return fetchFromGitHubReleaseFeed();
    }

    private UpdateMetadata fetchFromVercelFeed() {
        try {
            String raw = httpGetString(VERCEL_VERSION_URL, false);
            JSONObject obj = new JSONObject(raw);
            int code = obj.optInt("versionCode", 0);
            String name = obj.optString("versionName", "");
            String apkUrl = obj.optString("apkUrl", "");
            String notes = obj.optString("releaseNotes", "A newer StudySense release is ready to install.");
            if (apkUrl.startsWith("https://")) {
                return new UpdateMetadata(code, name, apkUrl, notes);
            }
        } catch (Exception ignored) {}
        return null;
    }

    private UpdateMetadata fetchFromGitHubReleaseFeed() {
        try {
            String raw = httpGetString(GITHUB_RELEASES_URL, true);
            JSONObject release = new JSONObject(raw);
            String tag = release.optString("tag_name", "").replaceFirst("^[vV]", "");
            String notes = release.optString("name", "Latest GitHub release");
            JSONArray assets = release.optJSONArray("assets");
            if (assets != null) {
                for (int i = 0; i < assets.length(); i++) {
                    JSONObject asset = assets.optJSONObject(i);
                    if (asset == null) continue;
                    String fileName = asset.optString("name", "").toLowerCase();
                    String dlUrl = asset.optString("browser_download_url", "");
                    if (fileName.endsWith(".apk") && dlUrl.startsWith("https://")) {
                        return new UpdateMetadata(0, tag, dlUrl, notes);
                    }
                }
            }
        } catch (Exception ignored) {}
        return null;
    }

    private String httpGetString(String urlStr, boolean githubHeaders) throws Exception {
        HttpURLConnection conn = null;
        try {
            conn = (HttpURLConnection) new URL(urlStr).openConnection();
            conn.setConnectTimeout(8000);
            conn.setReadTimeout(8000);
            conn.setInstanceFollowRedirects(true);
            conn.setRequestProperty("Cache-Control", "no-cache");
            if (githubHeaders) {
                conn.setRequestProperty("Accept", "application/vnd.github+json");
                conn.setRequestProperty("User-Agent", "StudySenseAndroid");
            }
            if (conn.getResponseCode() < 200 || conn.getResponseCode() >= 300) {
                throw new Exception("HTTP " + conn.getResponseCode());
            }
            StringBuilder sb = new StringBuilder();
            try (BufferedReader br = new BufferedReader(new InputStreamReader(conn.getInputStream(), StandardCharsets.UTF_8))) {
                String line;
                while ((line = br.readLine()) != null) sb.append(line);
            }
            return sb.toString();
        } finally {
            if (conn != null) conn.disconnect();
        }
    }

    private void showUpdateDialog(UpdateMetadata meta) {
        if (isFinishing() || isDestroyed()) return;
        String verLabel = (meta.versionName != null && !meta.versionName.isEmpty())
                ? "v" + meta.versionName
                : ("build " + meta.versionCode);
        new AlertDialog.Builder(this)
                .setTitle("StudySense Update (" + verLabel + ")")
                .setMessage(meta.releaseNotes)
                .setPositiveButton("Update Now", (d, w) -> startUpdateInstallFlow(meta.apkUrl))
                .setNegativeButton("Later", null)
                .show();
    }

    private void startUpdateInstallFlow(String apkUrl) {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O && !getPackageManager().canRequestPackageInstalls()) {
            pendingApkUrl = apkUrl;
            Intent permIntent = new Intent(
                    Settings.ACTION_MANAGE_UNKNOWN_APP_SOURCES,
                    Uri.parse("package:" + getPackageName())
            );
            startActivityForResult(permIntent, REQ_INSTALL_PERMISSION);
            return;
        }
        downloadAndInstallApk(apkUrl);
    }

    private void downloadAndInstallApk(String apkUrl) {
        notifyWebToast("Downloading StudySense update...", false);
        new Thread(() -> {
            HttpURLConnection conn = null;
            try {
                String currentUrl = apkUrl;
                for (int hops = 0; hops < 5; hops++) {
                    conn = (HttpURLConnection) new URL(currentUrl).openConnection();
                    conn.setConnectTimeout(10000);
                    conn.setReadTimeout(20000);
                    conn.setInstanceFollowRedirects(false);
                    int code = conn.getResponseCode();
                    if (code >= 300 && code < 400) {
                        String loc = conn.getHeaderField("Location");
                        conn.disconnect();
                        if (loc == null || !loc.startsWith("https://")) {
                            throw new Exception("Unsupported update redirect");
                        }
                        currentUrl = loc;
                        continue;
                    }
                    break;
                }

                if (conn == null || conn.getResponseCode() < 200 || conn.getResponseCode() >= 300) {
                    throw new Exception("Download HTTP error");
                }

                File updatesDir = new File(getCacheDir(), "updates");
                if (!updatesDir.exists()) updatesDir.mkdirs();
                File tmpApk = new File(updatesDir, "StudySense-update.tmp");
                File finalApk = new File(updatesDir, "StudySense-update.apk");

                try (InputStream in = new BufferedInputStream(conn.getInputStream());
                     FileOutputStream out = new FileOutputStream(tmpApk)) {
                    byte[] buf = new byte[8192];
                    int n;
                    while ((n = in.read(buf)) != -1) {
                        out.write(buf, 0, n);
                    }
                }

                if (!tmpApk.isFile() || tmpApk.length() < 10240) {
                    throw new Exception("Downloaded APK incomplete");
                }
                if (finalApk.exists()) finalApk.delete();
                if (!tmpApk.renameTo(finalApk)) {
                    throw new Exception("Could not finalize update file");
                }

                final Uri contentUri = new Uri.Builder()
                        .scheme("content")
                        .authority(FILEPROVIDER_AUTHORITY)
                        .appendPath("updates")
                        .appendPath(finalApk.getName())
                        .build();

                runOnUiThread(() -> launchInstaller(contentUri));
            } catch (Exception e) {
                notifyWebToast("Update download failed", true);
            } finally {
                if (conn != null) conn.disconnect();
            }
        }).start();
    }

    private void launchInstaller(Uri apkUri) {
        try {
            Intent installIntent;
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) {
                installIntent = new Intent(Intent.ACTION_VIEW);
                installIntent.setDataAndType(apkUri, "application/vnd.android.package-archive");
            } else {
                installIntent = new Intent(Intent.ACTION_INSTALL_PACKAGE);
                installIntent.setData(apkUri);
                installIntent.putExtra(Intent.EXTRA_NOT_UNKNOWN_SOURCE, true);
            }
            installIntent.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_ACTIVITY_NEW_TASK);
            startActivity(installIntent);
        } catch (Exception e) {
            notifyWebToast("Unable to launch Android package installer", true);
        }
    }

    private void notifyWebToast(String msg, boolean warning) {
        final String jsMsg = JSONObject.quote(msg);
        runOnUiThread(() -> {
            if (webView != null) {
                webView.evaluateJavascript("if(typeof showToast==='function')showToast(" + jsMsg + "," + warning + ");", null);
            }
        });
    }

    private static int compareSemver(String a, String b) {
        String[] pa = (a == null ? "" : a).replaceFirst("^[vV]", "").split("\\.");
        String[] pb = (b == null ? "" : b).replaceFirst("^[vV]", "").split("\\.");
        int len = Math.max(pa.length, pb.length);
        for (int i = 0; i < len; i++) {
            int va = parseIntSafe(i < pa.length ? pa[i] : "0");
            int vb = parseIntSafe(i < pb.length ? pb[i] : "0");
            if (va != vb) return Integer.compare(va, vb);
        }
        return 0;
    }

    private static int parseIntSafe(String s) {
        try {
            return Integer.parseInt(s.replaceAll("[^0-9].*$", ""));
        } catch (Exception e) {
            return 0;
        }
    }

    private static final class UpdateMetadata {
        final int versionCode;
        final String versionName;
        final String apkUrl;
        final String releaseNotes;

        UpdateMetadata(int versionCode, String versionName, String apkUrl, String releaseNotes) {
            this.versionCode = versionCode;
            this.versionName = versionName;
            this.apkUrl = apkUrl;
            this.releaseNotes = releaseNotes;
        }
    }
}
