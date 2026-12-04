package com.wk0t.pbr;

import android.graphics.Color;
import android.graphics.drawable.GradientDrawable;
import android.os.Bundle;
import android.view.Gravity;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.TextView;
import org.libsdl.app.SDLActivity;

import java.io.File;

/**
 * Activite Android principale (herite de SDLActivity) :
 * - Definit le dossier de travail sur getExternalFilesDir(null) (ou l'utilisateur copie sys/main.dol et files/).
 * - Ajoute une surcouche tactile Wiimote semi-transparente (Croix, A, B, 1, 2, +, -, HOME, Menu F1).
 * - Les manettes Bluetooth / USB-C sont gerees automatiquement par SDL2 GameController.
 */
public class MainActivity extends SDLActivity {
    private static final int B_LEFT  = 0x0001;
    private static final int B_RIGHT = 0x0002;
    private static final int B_DOWN  = 0x0004;
    private static final int B_UP    = 0x0008;
    private static final int B_PLUS  = 0x0010;
    private static final int B_TWO   = 0x0100;
    private static final int B_ONE   = 0x0200;
    private static final int B_B     = 0x0400;
    private static final int B_A     = 0x0800;
    private static final int B_MINUS = 0x1000;
    private static final int B_HOME  = 0x8000;

    private int touchMask = 0;
    private View overlayContainer;

    private static native void nativeSetDataDir(String dir);
    private static native void nativeSetTouchButtons(int mask);
    private static native void nativeSetTouchPointer(boolean valid, float nx, float ny);
    private static native void nativeToggleMenu();

    @Override
    protected String[] getLibraries() {
        return new String[] { "SDL2", "main" };
    }

    @Override
    protected String[] getArguments() {
        File root = getExternalFilesDir(null);
        if (root == null) root = getFilesDir();
        String base = root.getAbsolutePath();
        return new String[] {
            "--dol", base + "/RPBP01/sys/main.dol",
            "--files", base + "/RPBP01/files",
            "--nand", base + "/nand"
        };
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        File root = getExternalFilesDir(null);
        if (root == null) root = getFilesDir();
        if (!root.exists()) root.mkdirs();
        try {
            nativeSetDataDir(root.getAbsolutePath());
        } catch (UnsatisfiedLinkError ignored) {
        }
        installTouchOverlay();
    }

    private TextView makePadButton(String label, final int bit, int dpSize, int fillArgb) {
        float d = getResources().getDisplayMetrics().density;
        int px = Math.round(dpSize * d);
        TextView tv = new TextView(this);
        tv.setText(label);
        tv.setTextColor(Color.WHITE);
        tv.setTextSize(14f);
        tv.setGravity(Gravity.CENTER);
        GradientDrawable bg = new GradientDrawable();
        bg.setShape(GradientDrawable.OVAL);
        bg.setColor(fillArgb);
        bg.setStroke(Math.round(1.5f * d), 0x88FFFFFF);
        tv.setBackground(bg);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(px, px);
        int m = Math.round(4 * d);
        lp.setMargins(m, m, m, m);
        tv.setLayoutParams(lp);
        tv.setOnTouchListener((v, ev) -> {
            int act = ev.getActionMasked();
            if (act == MotionEvent.ACTION_DOWN || act == MotionEvent.ACTION_POINTER_DOWN) {
                touchMask |= bit;
                v.setAlpha(0.95f);
                nativeSetTouchButtons(touchMask);
            } else if (act == MotionEvent.ACTION_UP || act == MotionEvent.ACTION_CANCEL || act == MotionEvent.ACTION_POINTER_UP) {
                touchMask &= ~bit;
                v.setAlpha(0.60f);
                nativeSetTouchButtons(touchMask);
            }
            return true;
        });
        tv.setAlpha(0.60f);
        return tv;
    }

    private void installTouchOverlay() {
        ViewGroup root = (ViewGroup) getWindow().getDecorView().findViewById(android.R.id.content);
        if (root == null) return;
        float d = getResources().getDisplayMetrics().density;
        FrameLayout layer = new FrameLayout(this);
        layer.setLayoutParams(new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        // Croix directionnelle (bas gauche)
        LinearLayout dpad = new LinearLayout(this);
        dpad.setOrientation(LinearLayout.VERTICAL);
        dpad.setGravity(Gravity.CENTER);
        dpad.addView(makePadButton("^", B_UP, 48, 0x661C2438));
        LinearLayout mid = new LinearLayout(this);
        mid.setOrientation(LinearLayout.HORIZONTAL);
        mid.addView(makePadButton("<", B_LEFT, 48, 0x661C2438));
        mid.addView(makePadButton(">", B_RIGHT, 48, 0x661C2438));
        dpad.addView(mid);
        dpad.addView(makePadButton("v", B_DOWN, 48, 0x661C2438));
        FrameLayout.LayoutParams dlp = new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT,
                Gravity.BOTTOM | Gravity.START);
        dlp.setMargins(Math.round(18 * d), 0, 0, Math.round(18 * d));
        layer.addView(dpad, dlp);

        // Boutons A / B / 1 / 2 (bas droite)
        LinearLayout ab = new LinearLayout(this);
        ab.setOrientation(LinearLayout.VERTICAL);
        ab.setGravity(Gravity.CENTER);
        LinearLayout r1 = new LinearLayout(this);
        r1.addView(makePadButton("1", B_ONE, 44, 0x662B3550));
        r1.addView(makePadButton("2", B_TWO, 44, 0x662B3550));
        LinearLayout r2 = new LinearLayout(this);
        r2.addView(makePadButton("B", B_B, 56, 0x77C62828));
        r2.addView(makePadButton("A", B_A, 60, 0x771E88E5));
        ab.addView(r1);
        ab.addView(r2);
        FrameLayout.LayoutParams alp = new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT,
                Gravity.BOTTOM | Gravity.END);
        alp.setMargins(0, 0, Math.round(18 * d), Math.round(18 * d));
        layer.addView(ab, alp);

        // Barre superieure (- / HOME / + / F1 Menu / Masquer)
        LinearLayout top = new LinearLayout(this);
        top.setOrientation(LinearLayout.HORIZONTAL);
        top.addView(makePadButton("-", B_MINUS, 38, 0x661C2438));
        top.addView(makePadButton("H", B_HOME, 38, 0x661C2438));
        top.addView(makePadButton("+", B_PLUS, 38, 0x661C2438));
        TextView menuBtn = makePadButton("F1", 0, 42, 0x88D9A520);
        menuBtn.setOnTouchListener((v, ev) -> {
            if (ev.getActionMasked() == MotionEvent.ACTION_UP) nativeToggleMenu();
            return true;
        });
        top.addView(menuBtn);
        FrameLayout.LayoutParams tlp = new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT,
                Gravity.TOP | Gravity.CENTER_HORIZONTAL);
        tlp.setMargins(0, Math.round(8 * d), 0, 0);
        layer.addView(top, tlp);

        overlayContainer = layer;
        root.addView(layer);
    }
}
