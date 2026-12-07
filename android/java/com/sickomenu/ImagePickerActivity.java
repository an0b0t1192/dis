package com.sickomenu;

import android.app.Activity;
import android.content.Intent;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.net.Uri;
import android.os.Bundle;
import android.util.Log;

import java.io.File;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.lang.reflect.Field;

/**
 * Transparent helper Activity that opens Android's native Gallery / Document picker
 * (no storage permissions needed on Android 8-16), decodes any PNG/JPG/WEBP/HEIC image,
 * downscales it to a crisp 64x64 RGBA PNG, and saves it to:
 *   <filesDir>/CoreTools/custom_dummy.png
 * so native C++ (stb_image) can convert it to TextMeshPro pixel art at any grid size.
 */
public class ImagePickerActivity extends Activity {
    private static final String TAG = "SickoImgPicker";
    private static final int REQ_PICK_IMAGE = 7331;
    private static volatile String sSavedPath = "";
    private static volatile String sLastError = "";

    public static String getSavedImagePath() {
        if (sSavedPath != null && !sSavedPath.isEmpty()) {
            File f = new File(sSavedPath);
            if (f.exists() && f.length() > 0) return sSavedPath;
        }
        Activity act = getMainActivity();
        if (act != null) {
            File f = new File(new File(act.getFilesDir(), "CoreTools"), "custom_dummy.png");
            if (f.exists() && f.length() > 0) {
                sSavedPath = f.getAbsolutePath();
                return sSavedPath;
            }
        }
        return "";
    }

    public static String getLastError() {
        return sLastError != null ? sLastError : "";
    }

    private static Activity getMainActivity() {
        try {
            Class<?> cls = Class.forName("com.innersloth.spacemafia.EosUnityPlayerActivity");
            Field f = cls.getDeclaredField("sInstance");
            f.setAccessible(true);
            Object val = f.get(null);
            if (val instanceof Activity) return (Activity) val;
        } catch (Throwable ignored) {
        }
        return null;
    }

    public static boolean launchPicker() {
        Activity act = getMainActivity();
        if (act == null) {
            sLastError = "Main activity not ready.";
            return false;
        }
        try {
            Intent i = new Intent(act, ImagePickerActivity.class);
            i.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
            act.startActivity(i);
            return true;
        } catch (Throwable t) {
            sLastError = "Failed to open picker: " + t.getMessage();
            Log.e(TAG, sLastError, t);
            return false;
        }
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        sLastError = "";
        try {
            Intent pick = new Intent(Intent.ACTION_OPEN_DOCUMENT);
            pick.addCategory(Intent.CATEGORY_OPENABLE);
            pick.setType("image/*");
            startActivityForResult(pick, REQ_PICK_IMAGE);
        } catch (Throwable t) {
            // Fallback to ACTION_GET_CONTENT
            try {
                Intent pick = new Intent(Intent.ACTION_GET_CONTENT);
                pick.setType("image/*");
                startActivityForResult(Intent.createChooser(pick, "Select Image"), REQ_PICK_IMAGE);
            } catch (Throwable t2) {
                sLastError = "No gallery/file picker available.";
                Log.e(TAG, sLastError, t2);
                finish();
            }
        }
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        if (requestCode == REQ_PICK_IMAGE && resultCode == RESULT_OK && data != null) {
            Uri uri = data.getData();
            if (uri != null) {
                saveImageFromUri(uri);
            }
        }
        finish();
    }

    private void saveImageFromUri(Uri uri) {
        InputStream is = null;
        FileOutputStream fos = null;
        try {
            is = getContentResolver().openInputStream(uri);
            if (is == null) {
                sLastError = "Could not open selected image.";
                return;
            }
            Bitmap bmp = BitmapFactory.decodeStream(is);
            if (bmp == null) {
                sLastError = "Unsupported image format.";
                return;
            }

            // Cap to 64x64 preserving aspect ratio (keeps file tiny & fast for C++ box-averaging)
            int maxDim = 64;
            int w = bmp.getWidth();
            int h = bmp.getHeight();
            Bitmap outBmp = bmp;
            if (w > maxDim || h > maxDim) {
                float scale = Math.min((float) maxDim / w, (float) maxDim / h);
                int nw = Math.max(1, Math.round(w * scale));
                int nh = Math.max(1, Math.round(h * scale));
                outBmp = Bitmap.createScaledBitmap(bmp, nw, nh, true);
            }

            File dir = new File(getFilesDir(), "CoreTools");
            if (!dir.exists()) dir.mkdirs();
            File outFile = new File(dir, "custom_dummy.png");
            fos = new FileOutputStream(outFile);
            outBmp.compress(Bitmap.CompressFormat.PNG, 100, fos);
            fos.flush();

            sSavedPath = outFile.getAbsolutePath();
            sLastError = "";
            Log.i(TAG, "Saved custom dummy image: " + sSavedPath + " (" + outBmp.getWidth() + "x" + outBmp.getHeight() + ")");

            if (outBmp != bmp) outBmp.recycle();
            bmp.recycle();
        } catch (Throwable t) {
            sLastError = "Error saving image: " + t.getMessage();
            Log.e(TAG, sLastError, t);
        } finally {
            try { if (is != null) is.close(); } catch (Throwable ignored) {}
            try { if (fos != null) fos.close(); } catch (Throwable ignored) {}
        }
    }
}
