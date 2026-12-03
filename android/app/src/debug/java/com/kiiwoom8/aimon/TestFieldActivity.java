package com.kiiwoom8.aimon;

import android.app.Activity;
import android.os.Bundle;
import android.view.WindowManager;
import android.widget.EditText;

/** Debug build only: a screen with one text field for KeyboardTest (any app's field is the same to KeyboardWatch). It
 *  stands in for the old 바로가기 편집 form, removed when the editor moved to the web page (2026-12-03). */
public final class TestFieldActivity extends Activity {
    @Override public void onCreate(Bundle state) {
        super.onCreate(state);
        getWindow().setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_ADJUST_RESIZE);
        setContentView(new EditText(this));
    }
}
