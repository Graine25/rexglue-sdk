/**
 * @file        cmake/android/java/dev/rexglue/app/ReXActivity.java
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

package dev.rexglue.app;

import android.content.ClipData;
import android.content.Intent;
import android.content.pm.ActivityInfo;
import android.content.pm.PackageManager;
import android.database.Cursor;
import android.net.Uri;
import android.os.Bundle;
import android.os.ParcelFileDescriptor;
import android.provider.OpenableColumns;
import android.system.ErrnoException;
import android.system.Os;
import android.util.Log;

import java.io.File;
import java.nio.charset.StandardCharsets;

import org.libsdl.app.SDLActivity;

public class ReXActivity extends SDLActivity {
  private static final String TAG = "ReXGlue";
  private static final String LIBRARIES_KEY = "dev.rexglue.libraries";
  private static final String ARGUMENTS_KEY = "args";

  private String[] arguments = new String[0];

  @Override
  protected void onCreate(Bundle savedInstanceState) {
    final String[] extra = getIntent().getStringArrayExtra(ARGUMENTS_KEY);
    if (extra != null) {
      arguments = extra;
    }
    try {
      final File files = getExternalFilesDir(null);
      if (files != null) {
        Os.setenv("XDG_CONFIG_HOME", files.getAbsolutePath(), true);
        Os.setenv("XDG_DATA_HOME", files.getAbsolutePath(), true);
      }
      Os.setenv("TMPDIR", getCacheDir().getAbsolutePath(), true);
    } catch (ErrnoException e) {
      Log.e(TAG, "Setting the app folders failed: " + e.getMessage());
    }
    super.onCreate(savedInstanceState);
  }

  @Override
  protected void onActivityResult(int requestCode, int resultCode, Intent data) {
    if (resultCode == RESULT_OK && data != null) {
      final int access = data.getFlags()
          & (Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_GRANT_WRITE_URI_PERMISSION);
      keepAccess(data.getData(), access);
      final ClipData documents = data.getClipData();
      for (int i = 0; documents != null && i < documents.getItemCount(); i++) {
        keepAccess(documents.getItemAt(i).getUri(), access);
      }
    }
    super.onActivityResult(requestCode, resultCode, data);
  }

  private void keepAccess(Uri document, int access) {
    if (document == null || access == 0) {
      return;
    }
    try {
      getContentResolver().takePersistableUriPermission(document, access);
    } catch (SecurityException e) {
      Log.w(TAG, "Access to " + document + " ends when the app closes: " + e.getMessage());
    }
  }

  static int openDocument(String uri, String mode) {
    try {
      final ParcelFileDescriptor document =
          getContext().getContentResolver().openFileDescriptor(Uri.parse(uri), mode);
      return document != null ? document.detachFd() : -1;
    } catch (Exception e) {
      Log.e(TAG, "Opening " + uri + " failed: " + e.getMessage());
      return -1;
    }
  }

  static byte[] getDocumentName(String uri) {
    final String[] columns = {OpenableColumns.DISPLAY_NAME};
    try (Cursor cursor =
        getContext().getContentResolver().query(Uri.parse(uri), columns, null, null, null)) {
      if (cursor != null && cursor.moveToFirst() && !cursor.isNull(0)) {
        return cursor.getString(0).getBytes(StandardCharsets.UTF_8);
      }
    } catch (Exception e) {
      Log.e(TAG, "Reading the name of " + uri + " failed: " + e.getMessage());
    }
    return null;
  }

  @Override
  protected String[] getLibraries() {
    try {
      final ActivityInfo info =
          getPackageManager().getActivityInfo(getComponentName(), PackageManager.GET_META_DATA);
      final String names = info.metaData != null ? info.metaData.getString(LIBRARIES_KEY) : null;
      if (names != null && !names.isEmpty()) {
        final String[] libraries = names.split(",");
        for (int i = 0; i < libraries.length; i++) {
          libraries[i] = libraries[i].replaceFirst("^lib", "").replaceFirst("\\.so$", "");
        }
        return libraries;
      }
    } catch (PackageManager.NameNotFoundException e) {
      Log.e(TAG, "The activity has no meta-data: " + e.getMessage());
    }
    return new String[] {"main", "SDL3"};
  }

  @Override
  protected String getMainSharedObject() {
    return getContext().getApplicationInfo().nativeLibraryDir + "/lib" + getLibraries()[0] + ".so";
  }

  @Override
  protected String[] getArguments() {
    return arguments;
  }
}
