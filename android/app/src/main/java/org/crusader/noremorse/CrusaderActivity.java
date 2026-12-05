package org.crusader.noremorse;

import android.content.pm.ActivityInfo;
import android.content.pm.PackageInfo;
import android.content.res.AssetManager;
import android.os.Bundle;
import android.view.ViewGroup;
import android.widget.RelativeLayout;
import org.libsdl.app.SDLActivity;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;

public class CrusaderActivity extends SDLActivity {

    public static native void nativePadButton(int button, boolean pressed);
    public static native void nativePadAxis(int axis, int value);

    private TouchControlsView touchControls;

    @Override
    protected String[] getLibraries() {
        return new String[] {
            "c++_shared",
            "SDL2",
            "main"
        };
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        setRequestedOrientation(ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE);
        prepareStorage();
        super.onCreate(savedInstanceState);

        if (mLayout != null) {
            touchControls = new TouchControlsView(this);
            RelativeLayout.LayoutParams params = new RelativeLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.MATCH_PARENT
            );
            mLayout.addView(touchControls, params);
        }
    }

    @Override
    protected void onPause() {
        if (touchControls != null) {
            touchControls.releaseAllInputs();
        }
        super.onPause();
    }

    public void onGameUiStateChanged(final boolean inPlay, final boolean physicalPadConnected) {
        runOnUiThread(new Runnable() {
            @Override
            public void run() {
                if (touchControls != null) {
                    touchControls.setGameUiState(inPlay, physicalPadConnected);
                }
            }
        });
    }

    private File resolveBaseDir() {
        File dir = getExternalFilesDir(null);
        return dir != null ? dir : getFilesDir();
    }

    @Override
    protected String[] getArguments() {
        File dataDir = new File(resolveBaseDir(), "data");
        return new String[] { dataDir.getAbsolutePath() };
    }

    private void prepareStorage() {
        File baseDir = resolveBaseDir();
        File dataDir = new File(baseDir, "data");
        if (!dataDir.exists()) {
            dataDir.mkdirs();
        }

        String stamp = getApkStamp();
        File stampFile = new File(baseDir, ".runtime_version");
        if (stamp.equals(readSmallFile(stampFile))) {
            return;
        }

        try {
            copyAssetDir(getAssets(), "runtime", baseDir);
            try (FileOutputStream out = new FileOutputStream(stampFile)) {
                out.write(stamp.getBytes(StandardCharsets.UTF_8));
            }
        } catch (IOException e) {
            e.printStackTrace();
        }
    }

    private String getApkStamp() {
        try {
            PackageInfo info = getPackageManager().getPackageInfo(getPackageName(), 0);
            return info.versionName + "-" + info.lastUpdateTime;
        } catch (Exception e) {
            return "1";
        }
    }

    private String readSmallFile(File file) {
        if (!file.exists()) return "";
        try (FileInputStream in = new FileInputStream(file);
             ByteArrayOutputStream out = new ByteArrayOutputStream()) {
            byte[] buf = new byte[256];
            int len;
            while ((len = in.read(buf)) > 0) {
                out.write(buf, 0, len);
            }
            return new String(out.toByteArray(), StandardCharsets.UTF_8).trim();
        } catch (IOException e) {
            return "";
        }
    }

    private void copyAssetDir(AssetManager am, String assetPath, File outDir) throws IOException {
        String[] entries = am.list(assetPath);
        if (entries == null || entries.length == 0) {
            try (InputStream in = am.open(assetPath)) {
                File parent = outDir.getParentFile();
                if (parent != null && !parent.exists()) parent.mkdirs();
                try (OutputStream out = new FileOutputStream(outDir)) {
                    byte[] buf = new byte[16384];
                    int len;
                    while ((len = in.read(buf)) > 0) {
                        out.write(buf, 0, len);
                    }
                }
            } catch (IOException ignored) {
                // Empty directory in assets/
            }
            return;
        }
        if (!outDir.exists()) outDir.mkdirs();
        for (String entry : entries) {
            copyAssetDir(am, assetPath + "/" + entry, new File(outDir, entry));
        }
    }
}
