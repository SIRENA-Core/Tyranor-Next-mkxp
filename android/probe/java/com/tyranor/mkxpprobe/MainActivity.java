package com.tyranor.mkxpprobe;

import android.content.Intent;
import android.os.Bundle;
import android.util.Log;

import org.libsdl.mkxp.SDLActivity;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;

/**
 * Temporary M0 probe host. Not a product Activity.
 * Uses the dedicated SDL2 Android backend (org.libsdl.mkxp) in an isolated
 * application id; product integration uses com.core.mkxp.MkxpActivity.
 */
public class MainActivity extends SDLActivity {
    private static final String TAG = "MkxpProbe";
    private static final String[] RESULT_FILES = {
        "mri_probe_result.txt",
        "frame_probe_result.txt",
        "input_probe_result.txt"
    };

    private String gameDirPath;

    private void copyAssetFile(String assetPath, File dest) throws IOException {
        File parent = dest.getParentFile();
        if (parent != null && !parent.exists()) {
            parent.mkdirs();
        }
        try (InputStream in = getAssets().open(assetPath);
             OutputStream out = new FileOutputStream(dest)) {
            byte[] buffer = new byte[16384];
            int read;
            while ((read = in.read(buffer)) != -1) {
                out.write(buffer, 0, read);
            }
        }
    }

    private void copyAssetDir(String assetPath, File dest) throws IOException {
        String[] children = getAssets().list(assetPath);
        if (children == null || children.length == 0) {
            copyAssetFile(assetPath, dest);
            return;
        }
        if (!dest.exists() && !dest.mkdirs()) {
            throw new IOException("Cannot create " + dest.getAbsolutePath());
        }
        for (String child : children) {
            copyAssetDir(assetPath + "/" + child, new File(dest, child));
        }
    }

    private static void deleteRecursively(File file) {
        if (file == null || !file.exists()) {
            return;
        }
        if (file.isDirectory()) {
            File[] children = file.listFiles();
            if (children != null) {
                for (File child : children) {
                    deleteRecursively(child);
                }
            }
        }
        file.delete();
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        File gameDir = new File(getFilesDir(), "game");
        gameDirPath = gameDir.getAbsolutePath();
        try {
            deleteRecursively(gameDir);
            Intent intent = getIntent();
            String mode = intent != null ? intent.getStringExtra("mode") : null;
            String assetRoot = "game";
            String configAsset = "config/mkxp_game.json";
            if ("mri".equals(mode)) {
                configAsset = "config/mkxp_mri.json";
            } else if ("rgss1".equals(mode) || "rgss2".equals(mode) || "rgss3".equals(mode)) {
                assetRoot = "fixtures/" + mode;
                configAsset = "config/mkxp_" + mode + ".json";
            }
            copyAssetDir(assetRoot, gameDir);
            copyAssetFile(configAsset, new File(gameDir, "mkxp.json"));
            for (String name : RESULT_FILES) {
                File old = new File(gameDir, name);
                if (old.exists()) {
                    old.delete();
                }
            }
            Log.i(TAG, "Prepared probe assets at " + gameDirPath);
        } catch (IOException e) {
            Log.e(TAG, "Failed to prepare probe assets", e);
        }
        super.onCreate(savedInstanceState);
    }

    @Override
    protected void onDestroy() {
        logResults();
        super.onDestroy();
    }

    private void logResults() {
        if (gameDirPath == null) {
            return;
        }
        File gameDir = new File(gameDirPath);
        for (String name : RESULT_FILES) {
            File f = new File(gameDir, name);
            if (!f.exists()) {
                continue;
            }
            try (InputStream in = new java.io.FileInputStream(f)) {
                byte[] buf = in.readAllBytes();
                Log.i(TAG, "RESULT " + name + "=" + new String(buf, java.nio.charset.StandardCharsets.UTF_8).trim());
            } catch (IOException e) {
                Log.e(TAG, "Failed to read " + name, e);
            }
        }
    }

    @Override
    protected String[] getLibraries() {
        return new String[] { "SDL2_mkxp", "mkxp-z" };
    }

    @Override
    protected String[] getArguments() {
        return new String[] { "--mkxp-game=" + gameDirPath };
    }
}
