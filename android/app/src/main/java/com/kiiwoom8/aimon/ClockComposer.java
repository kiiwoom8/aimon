package com.kiiwoom8.aimon;

import android.content.Context;
import android.text.Editable;
import android.text.InputFilter;
import android.text.TextWatcher;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.HapticFeedbackConstants;
import android.view.inputmethod.EditorInfo;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.TextView;

import java.util.function.Consumer;

/* The line at the foot of a clock page: a field with a round send button, and above them the reason a change was refused. The field
   never takes the keyboard by itself. `submit` gets the trimmed words once and the field is empty; a refusal puts them back
   with `restore` (only when nothing was typed meanwhile). */
final class ClockComposer extends LinearLayout {
    private final ClockUi ui;
    private final TextView line;
    private final EditText field;
    private final ClockUi.SendButton send;
    private final Consumer<String> submit;
    private String problem = "";

    ClockComposer(Context c, ClockUi ui, String hint, int inputType, int maxLen, Consumer<String> submit) {
        super(c);
        this.ui = ui;
        this.submit = submit;
        PetBubble.Theme t = ui.t;
        setOrientation(VERTICAL);
        setPadding(ui.px(12), ui.px(8), ui.px(12), ui.px(12));
        line = ui.note("", t.bad);
        line.setPadding(ui.px(8), 0, ui.px(8), ui.px(6));
        line.setVisibility(GONE);
        addView(line);
        LinearLayout input = new LinearLayout(c);
        input.setOrientation(HORIZONTAL);
        input.setGravity(Gravity.BOTTOM);
        field = new EditText(c);
        field.setBackground(ui.round(t.surface2, 22));
        field.setPadding(ui.px(16), ui.px(11), ui.px(16), ui.px(11));
        field.setTextSize(TypedValue.COMPLEX_UNIT_SP, 16 * ui.ts);
        field.setTextColor(t.ink);
        field.setHintTextColor(t.ink3);
        field.setHighlightColor(t.accSoft);
        field.setHint(hint);
        field.setSingleLine(true);
        field.setInputType(inputType);
        field.setImeOptions(EditorInfo.IME_FLAG_NO_FULLSCREEN | EditorInfo.IME_ACTION_SEND);
        field.setFilters(new InputFilter[]{new InputFilter.LengthFilter(maxLen)});
        field.setOnEditorActionListener((v, action, ev) -> {
            if (action == EditorInfo.IME_ACTION_SEND) { go(); return true; }
            return false;
        });
        field.addTextChangedListener(new TextWatcher() {
            @Override public void beforeTextChanged(CharSequence s, int a, int b, int n) {}
            @Override public void onTextChanged(CharSequence s, int a, int b, int n) {}
            @Override public void afterTextChanged(Editable s) {
                clearProblem();
                send.ready = !s.toString().trim().isEmpty();
                send.invalidate();
            }
        });
        input.addView(field, ui.weight(1));
        send = ui.new SendButton(c);
        send.setContentDescription(Tx.t("CK_ADD"));
        send.setOnClickListener(v -> go());
        LayoutParams bl = new LayoutParams(ui.px(46), ui.px(46));
        bl.leftMargin = ui.px(8);
        input.addView(send, bl);
        addView(input);
    }

    private void go() {
        String text = field.getText().toString().trim();
        if (text.isEmpty()) return;
        clearProblem();
        field.setText("");
        send.performHapticFeedback(android.os.Build.VERSION.SDK_INT >= 30 ? HapticFeedbackConstants.CONFIRM : HapticFeedbackConstants.KEYBOARD_TAP);
        submit.accept(text);
    }

    EditText field() { return field; }

    /** the refused words come back when the line is still empty */
    void restore(String text) {
        if (field.getText().toString().trim().isEmpty()) {
            field.setText(text);
            field.setSelection(field.length());
        }
    }

    void problem(String why) {
        problem = why == null ? "" : why;
        line.setText(problem);
        line.setVisibility(problem.isEmpty() ? GONE : VISIBLE);
    }

    void clearProblem() {
        if (!problem.isEmpty()) problem("");
    }
}
