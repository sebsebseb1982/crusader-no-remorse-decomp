package org.crusader.noremorse;

import android.content.Context;
import android.content.SharedPreferences;
import android.graphics.Canvas;
import android.graphics.DashPathEffect;
import android.graphics.Paint;
import android.graphics.RectF;
import android.util.SparseIntArray;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;

import org.libsdl.app.SDLActivity;

import java.util.ArrayList;
import java.util.List;

public class TouchControlsView extends View {

    // SDL_GameControllerButton values
    private static final int SDL_BTN_A = 0;
    private static final int SDL_BTN_B = 1;
    private static final int SDL_BTN_X = 2;
    private static final int SDL_BTN_Y = 3;
    private static final int SDL_BTN_BACK = 4;
    private static final int SDL_BTN_START = 6;
    private static final int SDL_BTN_LEFTSTICK = 7;
    private static final int SDL_BTN_RIGHTSTICK = 8;
    private static final int SDL_BTN_LEFTSHOULDER = 9;
    private static final int SDL_BTN_RIGHTSHOULDER = 10;
    private static final int SDL_BTN_DPAD_UP = 11;
    private static final int SDL_BTN_DPAD_DOWN = 12;
    private static final int SDL_BTN_DPAD_LEFT = 13;
    private static final int SDL_BTN_DPAD_RIGHT = 14;

    // SDL_GameControllerAxis values
    private static final int SDL_AXIS_LEFTX = 0;
    private static final int SDL_AXIS_LEFTY = 1;
    private static final int SDL_AXIS_RIGHTX = 2;
    private static final int SDL_AXIS_RIGHTY = 3;
    private static final int SDL_AXIS_TRIGGERLEFT = 4;
    private static final int SDL_AXIS_TRIGGERRIGHT = 5;

    // Internal UI actions
    private static final int UI_TOGGLE_HIDE = 1;
    private static final int UI_TOGGLE_EDIT = 2;
    private static final int UI_SCALE_DOWN = 3;
    private static final int UI_SCALE_UP = 4;
    private static final int UI_ALPHA_DOWN = 5;
    private static final int UI_ALPHA_UP = 6;
    private static final int UI_RESET = 7;

    // Pointer owner tags
    private static final int OWNER_NONE = -999;
    private static final int OWNER_LEFT_STICK = -10;
    private static final int OWNER_RIGHT_STICK = -11;
    private static final int BASE_COMBAT = 0;
    private static final int BASE_TOP = 1000;
    private static final int BASE_MENU = 2000;
    private static final int BASE_SETTINGS = 3000;
    private static final int BASE_HIDDEN_PILL = 4000;

    private static final String PREFS_NAME = "crusader_touch_prefs";
    private static final String KEY_SCALE = "scale_pct";
    private static final String KEY_ALPHA = "alpha_pct";
    private static final String POS_PREFIX = "pos_";
    private static final int DEFAULT_SCALE = 140;

    private enum ActionType { PAD_BUTTON, PAD_TRIGGER, KEY_CODE, UI_ACTION }

    private static final class Button {
        final String id;
        final String label;
        final String subLabel;
        final ActionType type;
        final int code;
        final boolean round;
        final boolean accent;
        final boolean draggable;
        final boolean combatOnly;
        final RectF rect;
        int holdCount = 0;

        Button(String id, String label, String subLabel, ActionType type, int code,
               boolean round, boolean accent, boolean draggable, boolean combatOnly, RectF rect) {
            this.id = id;
            this.label = label;
            this.subLabel = subLabel;
            this.type = type;
            this.code = code;
            this.round = round;
            this.accent = accent;
            this.draggable = draggable;
            this.combatOnly = combatOnly;
            this.rect = rect;
        }
    }

    private static final class Stick {
        final String id;
        final String label;
        final int axisX;
        final int axisY;
        float restCx, restCy;
        float activeCx, activeCy;
        float radius;
        float normX = 0f, normY = 0f;
        int pointerId = -1;

        Stick(String id, String label, int axisX, int axisY) {
            this.id = id;
            this.label = label;
            this.axisX = axisX;
            this.axisY = axisY;
        }

        boolean containsResting(float x, float y) {
            float dx = x - restCx;
            float dy = y - restCy;
            float hitR = radius * 1.15f;
            return dx * dx + dy * dy <= hitR * hitR;
        }
    }

    private final List<Button> combatButtons = new ArrayList<>();
    private final List<Button> topButtons = new ArrayList<>();
    private final List<Button> menuButtons = new ArrayList<>();
    private final List<Button> settingsButtons = new ArrayList<>();
    private Button hiddenPillButton;

    private final Stick leftStick = new Stick("stick_left", "MOVE", SDL_AXIS_LEFTX, SDL_AXIS_LEFTY);
    private final Stick rightStick = new Stick("stick_right", "AIM", SDL_AXIS_RIGHTX, SDL_AXIS_RIGHTY);
    private final SparseIntArray pointerToOwner = new SparseIntArray();

    private final Paint fillIdle = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint fillPressed = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint fillAccent = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint borderIdle = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint borderPressed = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint borderAccent = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint borderEdit = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint knobPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint textPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint subTextPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint topTextPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint panelBg = new Paint(Paint.ANTI_ALIAS_FLAG);

    private final SharedPreferences prefs;
    private int scalePct;
    private int alphaPct;
    private boolean inPlay = true;
    private boolean physicalPadConnected = false;
    private boolean hidden = false;
    private boolean editMode = false;
    private float cornerRadius = 14f;
    private float topBarBottom = 70f;
    private final RectF settingsPanelRect = new RectF();
    private float sizeReadoutX, sizeReadoutY, alphaReadoutX, alphaReadoutY, hintY;

    // Drag-to-reposition state during Edit Mode
    private int dragPointerId = -1;
    private Button dragButton = null;
    private Stick dragStick = null;
    private float dragOffsetX = 0f;
    private float dragOffsetY = 0f;

    public TouchControlsView(Context context) {
        super(context);
        setFocusable(false);
        setFocusableInTouchMode(false);

        prefs = context.getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE);
        scalePct = clamp(prefs.getInt(KEY_SCALE, DEFAULT_SCALE), 60, 180);
        alphaPct = clamp(prefs.getInt(KEY_ALPHA, 70), 25, 100);

        fillIdle.setStyle(Paint.Style.FILL);
        fillPressed.setStyle(Paint.Style.FILL);
        fillAccent.setStyle(Paint.Style.FILL);

        borderIdle.setStyle(Paint.Style.STROKE);
        borderIdle.setStrokeWidth(2.5f);
        borderPressed.setStyle(Paint.Style.STROKE);
        borderPressed.setStrokeWidth(3.5f);
        borderAccent.setStyle(Paint.Style.STROKE);
        borderAccent.setStrokeWidth(3.0f);

        borderEdit.setStyle(Paint.Style.STROKE);
        borderEdit.setStrokeWidth(3.0f);
        borderEdit.setColor(0xEE55FF99);
        borderEdit.setPathEffect(new DashPathEffect(new float[]{12f, 8f}, 0f));

        knobPaint.setStyle(Paint.Style.FILL);
        textPaint.setTextAlign(Paint.Align.CENTER);
        subTextPaint.setTextAlign(Paint.Align.CENTER);
        topTextPaint.setTextAlign(Paint.Align.CENTER);

        panelBg.setStyle(Paint.Style.FILL);
        panelBg.setColor(0xD8121815);

        applyAlpha();
    }

    public void setGameUiState(boolean nowInPlay, boolean nowPhysicalPad) {
        boolean changed = false;
        if (this.physicalPadConnected != nowPhysicalPad) {
            this.physicalPadConnected = nowPhysicalPad;
            this.hidden = nowPhysicalPad;
            if (nowPhysicalPad) {
                editMode = false;
                releaseAllInputs();
            }
            changed = true;
        }
        if (this.inPlay != nowInPlay) {
            this.inPlay = nowInPlay;
            if (!editMode) releaseGameplayInputs();
            changed = true;
        }
        if (changed) invalidate();
    }

    private void applyAlpha() {
        float a = alphaPct / 100f;
        fillIdle.setColor(argb(0.35f * a, 0, 0, 0));
        fillPressed.setColor(argb(0.75f * a, 60, 115, 75));
        fillAccent.setColor(argb(0.45f * a, 145, 28, 28));
        borderIdle.setColor(argb(0.75f * a, 210, 220, 215));
        borderPressed.setColor(argb(Math.min(1f, 0.95f * a + 0.15f), 255, 255, 255));
        borderAccent.setColor(argb(0.90f * a, 240, 85, 85));
        knobPaint.setColor(argb(0.65f * a, 220, 235, 225));
        textPaint.setColor(argb(Math.min(1f, 0.92f * a + 0.15f), 255, 255, 255));
        subTextPaint.setColor(argb(0.75f * a, 190, 225, 200));
        topTextPaint.setColor(argb(Math.min(1f, 0.90f * a + 0.18f), 245, 255, 248));
    }

    private static int argb(float alpha, int r, int g, int b) {
        int ia = clamp(Math.round(alpha * 255f), 0, 255);
        return (ia << 24) | (r << 16) | (g << 8) | b;
    }

    private static int clamp(int v, int lo, int hi) {
        return Math.max(lo, Math.min(hi, v));
    }

    private static float clampf(float v, float lo, float hi) {
        return Math.max(lo, Math.min(hi, v));
    }

    @Override
    protected void onSizeChanged(int w, int h, int oldw, int oldh) {
        super.onSizeChanged(w, h, oldw, oldh);
        releaseAllInputs();
        rebuildLayout(w, h);
    }

    private void rebuildLayout(int w, int h) {
        combatButtons.clear();
        topButtons.clear();
        menuButtons.clear();
        settingsButtons.clear();
        if (w <= 0 || h <= 0) return;

        float fw = w;
        float fh = h;
        float scale = scalePct / 100f;
        float u = Math.min(fh * 0.11f, fw * 0.062f) * scale;
        float marginX = Math.max(fh * 0.06f, fw * 0.045f);
        float marginY = fh * 0.1f;
        float gap = u * 0.15f;
        cornerRadius = u * 0.18f;

        textPaint.setTextSize(Math.max(18f, u * 0.24f));
        subTextPaint.setTextSize(Math.max(13f, u * 0.16f));

        // --- TOP-CENTER BAR ---
        float tbH = Math.max(40f, fh * 0.062f);
        float tbW = Math.min(tbH * 1.48f, (fw * 0.52f) / 7.5f);
        float tbGap = tbH * 0.14f;
        float tbY = marginY * 0.6f;
        topBarBottom = tbY + tbH + marginY;
        topTextPaint.setTextSize(Math.max(15f, tbH * 0.34f));

        float totalTbW = 7f * tbW + 6f * tbGap;
        float tbX = (fw - totalTbW) * 0.5f;

        addTop("top_menu", "MENU", ActionType.PAD_BUTTON, SDL_BTN_START, false, tbX, tbY, tbW, tbH);
        addTop("top_light", "LIGHT", ActionType.PAD_BUTTON, SDL_BTN_BACK, true, tbX + (tbW + tbGap), tbY, tbW, tbH);
        addTop("top_qs", "QS", ActionType.KEY_CODE, KeyEvent.KEYCODE_F5, true, tbX + 2f * (tbW + tbGap), tbY, tbW, tbH);
        addTop("top_ql", "QL", ActionType.KEY_CODE, KeyEvent.KEYCODE_F4, true, tbX + 3f * (tbW + tbGap), tbY, tbW, tbH);
        addTop("top_al", "AL", ActionType.KEY_CODE, KeyEvent.KEYCODE_F6, true, tbX + 4f * (tbW + tbGap), tbY, tbW, tbH);
        addTop("top_hide", "HIDE", ActionType.UI_ACTION, UI_TOGGLE_HIDE, false, tbX + 5f * (tbW + tbGap), tbY, tbW, tbH);
        addTop("top_edit", "EDIT", ActionType.UI_ACTION, UI_TOGGLE_EDIT, false, tbX + 6f * (tbW + tbGap), tbY, tbW, tbH);

        float pillW = tbW * 1.15f;
        hiddenPillButton = new Button("pill_show", "PAD", null, ActionType.UI_ACTION, UI_TOGGLE_HIDE,
                false, false, false, false,
                new RectF((fw - pillW) * 0.5f, tbY, (fw + pillW) * 0.5f, tbY + tbH * 0.85f));

        // --- EDIT MODE PANEL (SIZE + ALPHA + DRAG HINT) ---
        float pW = Math.min(fw * 0.56f, tbH * 9.5f);
        float pH = tbH * 3.35f;
        float pX = (fw - pW) * 0.5f;
        float pY = topBarBottom + tbGap;
        settingsPanelRect.set(pX, pY, pX + pW, pY + pH);

        float sbH = tbH * 0.85f;
        float sbW = sbH * 1.1f;
        float row1Y = pY + sbH * 0.28f;
        float row2Y = row1Y + sbH + sbH * 0.22f;
        hintY = row2Y + sbH + sbH * 0.55f;
        float leftCol = pX + pW * 0.34f;
        float rightCol = pX + pW * 0.62f;

        sizeReadoutX = (leftCol + sbW + rightCol) * 0.5f;
        sizeReadoutY = row1Y + sbH * 0.5f;
        alphaReadoutX = sizeReadoutX;
        alphaReadoutY = row2Y + sbH * 0.5f;

        addSettings("-", UI_SCALE_DOWN, leftCol, row1Y, sbW, sbH);
        addSettings("+", UI_SCALE_UP, rightCol, row1Y, sbW, sbH);
        addSettings("-", UI_ALPHA_DOWN, leftCol, row2Y, sbW, sbH);
        addSettings("+", UI_ALPHA_UP, rightCol, row2Y, sbW, sbH);
        addSettings("RESET", UI_RESET, pX + pW - sbW * 1.65f, row1Y, sbW * 1.45f, sbH);
        addSettings("DONE", UI_TOGGLE_EDIT, pX + pW - sbW * 1.65f, row2Y, sbW * 1.45f, sbH);

        // --- COMBAT CONTROLS (with saved custom positions applied if present) ---
        float shW = u * 1.05f;
        float shH = u * 0.62f;
        addCombat("btn_roll_l", "ROLL L", "LB", ActionType.PAD_BUTTON, SDL_BTN_LEFTSHOULDER, false, false,
                marginX, marginY, shW, shH, fw, fh);
        addCombat("btn_deton", "DETON", "LT", ActionType.PAD_TRIGGER, SDL_AXIS_TRIGGERLEFT, false, false,
                marginX + shW + gap, marginY, shW, shH, fw, fh);

        float stickR = u * 1.12f;
        leftStick.radius = stickR;
        placeStick(leftStick, marginX + stickR, fh - marginY - stickR, fw, fh);

        float runSize = u * 0.90f;
        addCombat("btn_run", "RUN", "L3", ActionType.PAD_BUTTON, SDL_BTN_LEFTSTICK, true, false,
                leftStick.restCx + stickR + gap * 1.1f, leftStick.restCy - runSize * 0.35f, runSize, runSize, fw, fh);

        float dSz = u * 0.58f;
        float dGap = u * 0.08f;
        float dCenterX = marginX + stickR;
        float dBottomY = (fh - marginY - stickR) - stickR - gap * 1.3f;
        float dMidY = dBottomY - dSz * 2f - dGap;
        addCombat("btn_use", "USE", null, ActionType.PAD_BUTTON, SDL_BTN_DPAD_UP, false, false,
                dCenterX - dSz * 0.5f, dMidY - dSz - dGap, dSz, dSz, fw, fh);
        addCombat("btn_med", "MED", null, ActionType.PAD_BUTTON, SDL_BTN_DPAD_DOWN, false, false,
                dCenterX - dSz * 0.5f, dMidY + dSz + dGap, dSz, dSz, fw, fh);
        addCombat("btn_prev_item", "<", null, ActionType.PAD_BUTTON, SDL_BTN_DPAD_LEFT, false, false,
                dCenterX - dSz * 1.5f - dGap, dMidY, dSz, dSz, fw, fh);
        addCombat("btn_next_item", ">", null, ActionType.PAD_BUTTON, SDL_BTN_DPAD_RIGHT, false, false,
                dCenterX + dSz * 0.5f + dGap, dMidY, dSz, dSz, fw, fh);

        float rEdge = fw - marginX;
        addCombat("btn_roll_r", "ROLL R", "RB", ActionType.PAD_BUTTON, SDL_BTN_RIGHTSHOULDER, false, false,
                rEdge - shW, marginY, shW, shH, fw, fh);
        addCombat("btn_crouch", "CROUCH", "R3", ActionType.PAD_BUTTON, SDL_BTN_RIGHTSTICK, false, false,
                rEdge - 2f * shW - gap, marginY, shW, shH, fw, fh);

        rightStick.radius = stickR;
        placeStick(rightStick, rEdge - stickR, fh - marginY - stickR, fw, fh);

        float fireSz = u * 1.22f;
        addCombat("btn_fire", "FIRE", "RT", ActionType.PAD_TRIGGER, SDL_AXIS_TRIGGERRIGHT, true, true,
                rightStick.restCx - stickR - gap * 1.1f - fireSz, rightStick.restCy - fireSz * 0.65f, fireSz, fireSz, fw, fh);

        float fSz = u * 0.80f;
        float fRow1Y = (fh - marginY - stickR) - stickR - gap * 1.3f - fSz;
        float fRow0Y = fRow1Y - gap - fSz;
        float fCol1X = rEdge - fSz;
        float fCol0X = fCol1X - gap - fSz;

        addCombat("btn_wpn", "WPN", "Y", ActionType.PAD_BUTTON, SDL_BTN_Y, true, false, fCol0X, fRow0Y, fSz, fSz, fw, fh);
        addCombat("btn_act", "ACT", "X", ActionType.PAD_BUTTON, SDL_BTN_X, true, false, fCol1X, fRow0Y, fSz, fSz, fw, fh);
        addCombat("btn_sel", "SEL", "A", ActionType.PAD_BUTTON, SDL_BTN_A, true, false, fCol0X, fRow1Y, fSz, fSz, fw, fh);
        addCombat("btn_jmp", "JMP", "B", ActionType.PAD_BUTTON, SDL_BTN_B, true, false, fCol1X, fRow1Y, fSz, fSz, fw, fh);

        // --- MENU / SHOP / KEYPAD NAVIGATION CONTROLS (shown automatically when !inPlay) ---
        float mSz = Math.max(54f, u * 0.90f);
        float mGap = mSz * 0.14f;
        float mPadLeft = marginX;
        float mPadBottom = fh - marginY - mSz;
        float mMidX = mPadLeft + mSz + mGap;

        addMenu("menu_up", "\u2191", null, SDL_BTN_DPAD_UP, false, mMidX, mPadBottom - mSz - mGap, mSz, mSz);
        addMenu("menu_down", "\u2193", null, SDL_BTN_DPAD_DOWN, false, mMidX, mPadBottom, mSz, mSz);
        addMenu("menu_left", "\u2190", null, SDL_BTN_DPAD_LEFT, false, mPadLeft, mPadBottom - mSz * 0.5f, mSz, mSz);
        addMenu("menu_right", "\u2192", null, SDL_BTN_DPAD_RIGHT, false, mMidX + mSz + mGap, mPadBottom - mSz * 0.5f, mSz, mSz);

        float actSz = Math.max(64f, u * 1.05f);
        float okX = fw - marginX - actSz;
        float okY = fh - marginY - actSz;
        addMenu("menu_ok", "OK", "A", SDL_BTN_A, true, okX, okY, actSz, actSz);
        addMenu("menu_back", "BACK", "B", SDL_BTN_B, true, okX - actSz - mGap * 1.5f, okY - actSz * 0.25f, actSz, actSz);
    }

    private void placeStick(Stick s, float defCx, float defCy, float fw, float fh) {
        float cx = loadSavedCoord(s.id, "x", defCx / fw) * fw;
        float cy = loadSavedCoord(s.id, "y", defCy / fh) * fh;
        s.restCx = clampf(cx, s.radius + 8f, fw - s.radius - 8f);
        s.restCy = clampf(cy, s.radius + 8f, fh - s.radius - 8f);
        if (s.pointerId < 0) {
            s.activeCx = s.restCx;
            s.activeCy = s.restCy;
        }
    }

    private void addCombat(String id, String label, String subLabel, ActionType type, int code,
                           boolean round, boolean accent, float defX, float defY,
                           float bw, float bh, float fw, float fh) {
        float cx = loadSavedCoord(id, "x", (defX + bw * 0.5f) / fw) * fw;
        float cy = loadSavedCoord(id, "y", (defY + bh * 0.5f) / fh) * fh;
        cx = clampf(cx, bw * 0.5f + 4f, fw - bw * 0.5f - 4f);
        cy = clampf(cy, bh * 0.5f + 4f, fh - bh * 0.5f - 4f);
        combatButtons.add(new Button(id, label, subLabel, type, code, round, accent, true, true,
                new RectF(cx - bw * 0.5f, cy - bh * 0.5f, cx + bw * 0.5f, cy + bh * 0.5f)));
    }

    private void addTop(String id, String label, ActionType type, int code, boolean combatOnly,
                        float x, float y, float w, float h) {
        topButtons.add(new Button(id, label, null, type, code, false, false, false, combatOnly,
                new RectF(x, y, x + w, y + h)));
    }

    private void addMenu(String id, String label, String subLabel, int sdlBtn, boolean round,
                         float x, float y, float w, float h) {
        menuButtons.add(new Button(id, label, subLabel, ActionType.PAD_BUTTON, sdlBtn, round, false, false, false,
                new RectF(x, y, x + w, y + h)));
    }

    private void addSettings(String label, int uiAction, float x, float y, float w, float h) {
        settingsButtons.add(new Button("set_" + label, label, null, ActionType.UI_ACTION, uiAction,
                false, false, false, false, new RectF(x, y, x + w, y + h)));
    }

    private float loadSavedCoord(String id, String axis, float fallback) {
        return prefs.getFloat(POS_PREFIX + id + "_" + axis, fallback);
    }

    private void saveCoord(String id, float cx, float cy) {
        int w = getWidth();
        int h = getHeight();
        if (w <= 0 || h <= 0) return;
        prefs.edit()
                .putFloat(POS_PREFIX + id + "_x", cx / (float) w)
                .putFloat(POS_PREFIX + id + "_y", cy / (float) h)
                .apply();
    }

    @Override
    protected void onDraw(Canvas canvas) {
        super.onDraw(canvas);

        if (hidden && !editMode) {
            if (hiddenPillButton != null) drawButton(canvas, hiddenPillButton, topTextPaint, false);
            return;
        }

        boolean showCombat = editMode || inPlay;

        for (Button b : topButtons) {
            if (!showCombat && b.combatOnly) continue;
            drawButton(canvas, b, topTextPaint, false);
        }

        if (showCombat) {
            drawStick(canvas, leftStick);
            drawStick(canvas, rightStick);
            for (Button b : combatButtons) {
                drawButton(canvas, b, textPaint, editMode);
            }
        } else {
            for (Button b : menuButtons) {
                drawButton(canvas, b, textPaint, false);
            }
        }

        if (editMode) {
            canvas.drawRoundRect(settingsPanelRect, 18f, 18f, panelBg);
            canvas.drawRoundRect(settingsPanelRect, 18f, 18f, borderEdit);

            Paint.FontMetrics fm = topTextPaint.getFontMetrics();
            float textOff = -(fm.ascent + fm.descent) * 0.5f;
            float labelX = settingsPanelRect.left + settingsPanelRect.width() * 0.16f;

            canvas.drawText("SIZE", labelX, sizeReadoutY + textOff, topTextPaint);
            canvas.drawText(scalePct + "%", sizeReadoutX, sizeReadoutY + textOff, topTextPaint);
            canvas.drawText("ALPHA", labelX, alphaReadoutY + textOff, topTextPaint);
            canvas.drawText(alphaPct + "%", alphaReadoutX, alphaReadoutY + textOff, topTextPaint);
            canvas.drawText("DRAG ANY BUTTON OR STICK TO MOVE",
                    settingsPanelRect.centerX(), hintY + textOff, subTextPaint);

            for (Button sb : settingsButtons) {
                drawButton(canvas, sb, topTextPaint, false);
            }
        }
    }

    private void drawStick(Canvas canvas, Stick s) {
        boolean active = s.pointerId >= 0;
        float cx = editMode ? s.restCx : s.activeCx;
        float cy = editMode ? s.restCy : s.activeCy;

        canvas.drawCircle(cx, cy, s.radius, active ? fillPressed : fillIdle);
        canvas.drawCircle(cx, cy, s.radius, editMode ? borderEdit : (active ? borderPressed : borderIdle));

        float kx = cx + (editMode ? 0f : s.normX * (s.radius * 0.58f));
        float ky = cy + (editMode ? 0f : s.normY * (s.radius * 0.58f));
        float knobR = s.radius * 0.36f;
        canvas.drawCircle(kx, ky, knobR, knobPaint);
        canvas.drawCircle(kx, ky, knobR, active ? borderPressed : borderIdle);

        if (!active || editMode) {
            Paint.FontMetrics fm = subTextPaint.getFontMetrics();
            float off = -(fm.ascent + fm.descent) * 0.5f;
            canvas.drawText(s.label, cx, cy + off, subTextPaint);
        }
    }

    private void drawButton(Canvas canvas, Button b, Paint labelPaint, boolean showEditBorder) {
        boolean pressed = b.holdCount > 0;
        Paint fill = pressed ? fillPressed : (b.accent ? fillAccent : fillIdle);
        Paint border = showEditBorder ? borderEdit
                : (pressed ? borderPressed : (b.accent ? borderAccent : borderIdle));

        if (b.round) {
            float r = Math.min(b.rect.width(), b.rect.height()) * 0.5f;
            canvas.drawCircle(b.rect.centerX(), b.rect.centerY(), r, fill);
            canvas.drawCircle(b.rect.centerX(), b.rect.centerY(), r, border);
        } else {
            canvas.drawRoundRect(b.rect, cornerRadius, cornerRadius, fill);
            canvas.drawRoundRect(b.rect, cornerRadius, cornerRadius, border);
        }

        Paint.FontMetrics fm = labelPaint.getFontMetrics();
        float textOff = -(fm.ascent + fm.descent) * 0.5f;
        float cx = b.rect.centerX();
        float cy = b.rect.centerY();

        if (b.subLabel != null) {
            canvas.drawText(b.label, cx, cy - b.rect.height() * 0.08f + textOff * 0.6f, labelPaint);
            canvas.drawText(b.subLabel, cx, cy + b.rect.height() * 0.28f, subTextPaint);
        } else {
            canvas.drawText(b.label, cx, cy + textOff, labelPaint);
        }
    }

    private void sendStick(Stick s, float x, float y) {
        float dx = x - s.activeCx;
        float dy = y - s.activeCy;
        float dist = (float) Math.hypot(dx, dy);
        float norm = Math.min(1f, dist / s.radius);

        if (dist > 0.001f) {
            s.normX = (dx / dist) * norm;
            s.normY = (dy / dist) * norm;
        } else {
            s.normX = 0f;
            s.normY = 0f;
        }

        // 10% deadzone rescaled safely above SDL's digital threshold (16000)
        int ax = 0;
        int ay = 0;
        if (norm > 0.10f && dist > 0.001f) {
            float remapped = 0.56f + 0.44f * ((norm - 0.10f) / 0.90f);
            ax = clamp(Math.round((dx / dist) * remapped * 32767f), -32767, 32767);
            ay = clamp(Math.round((dy / dist) * remapped * 32767f), -32767, 32767);
        }
        safeNativeAxis(s.axisX, ax);
        safeNativeAxis(s.axisY, ay);
        invalidate();
    }

    private void resetStick(Stick s) {
        s.pointerId = -1;
        s.activeCx = s.restCx;
        s.activeCy = s.restCy;
        s.normX = 0f;
        s.normY = 0f;
        safeNativeAxis(s.axisX, 0);
        safeNativeAxis(s.axisY, 0);
    }

    private void handleUiAction(int action) {
        switch (action) {
            case UI_TOGGLE_HIDE:
                hidden = !hidden;
                if (hidden) {
                    editMode = false;
                    clearDrag();
                    releaseGameplayInputs();
                }
                invalidate();
                break;
            case UI_TOGGLE_EDIT:
                editMode = !editMode;
                clearDrag();
                if (editMode) {
                    hidden = false;
                    releaseGameplayInputs();
                }
                invalidate();
                break;
            case UI_SCALE_DOWN:
                updatePrefs(scalePct - 5, alphaPct);
                break;
            case UI_SCALE_UP:
                updatePrefs(scalePct + 5, alphaPct);
                break;
            case UI_ALPHA_DOWN:
                updatePrefs(scalePct, alphaPct - 5);
                break;
            case UI_ALPHA_UP:
                updatePrefs(scalePct, alphaPct + 5);
                break;
            case UI_RESET:
                resetAllCustomLayout();
                break;
            default:
                break;
        }
    }

    private void resetAllCustomLayout() {
        SharedPreferences.Editor ed = prefs.edit();
        for (String key : prefs.getAll().keySet()) {
            if (key.startsWith(POS_PREFIX)) ed.remove(key);
        }
        scalePct = DEFAULT_SCALE;
        alphaPct = 70;
        ed.putInt(KEY_SCALE, scalePct).putInt(KEY_ALPHA, alphaPct).apply();
        applyAlpha();
        clearDrag();
        releaseGameplayInputs();
        rebuildLayout(getWidth(), getHeight());
        invalidate();
    }

    private void updatePrefs(int newScale, int newAlpha) {
        int clampedScale = clamp(newScale, 60, 180);
        int clampedAlpha = clamp(newAlpha, 25, 100);
        boolean scaleChanged = clampedScale != scalePct;
        scalePct = clampedScale;
        alphaPct = clampedAlpha;
        prefs.edit().putInt(KEY_SCALE, scalePct).putInt(KEY_ALPHA, alphaPct).apply();
        applyAlpha();
        if (scaleChanged) {
            releaseGameplayInputs();
            rebuildLayout(getWidth(), getHeight());
        }
        invalidate();
    }

    private void clearDrag() {
        dragPointerId = -1;
        dragButton = null;
        dragStick = null;
    }

    private void pressButton(Button b) {
        b.holdCount++;
        if (b.type == ActionType.UI_ACTION) {
            handleUiAction(b.code);
            return;
        }
        if (b.holdCount == 1) {
            dispatchButton(b, true);
        }
        invalidate();
    }

    private void releaseButton(Button b) {
        if (b.holdCount <= 0) return;
        b.holdCount--;
        if (b.type != ActionType.UI_ACTION && b.holdCount == 0) {
            dispatchButton(b, false);
        }
        invalidate();
    }

    private void dispatchButton(Button b, boolean pressed) {
        switch (b.type) {
            case PAD_BUTTON:
                safeNativeButton(b.code, pressed);
                break;
            case PAD_TRIGGER:
                safeNativeAxis(b.code, pressed ? 32767 : 0);
                break;
            case KEY_CODE:
                if (pressed) SDLActivity.onNativeKeyDown(b.code);
                else SDLActivity.onNativeKeyUp(b.code);
                break;
            default:
                break;
        }
    }

    private void releaseList(List<Button> list) {
        for (Button b : list) {
            if (b.type != ActionType.UI_ACTION && b.holdCount > 0) {
                dispatchButton(b, false);
            }
            b.holdCount = 0;
        }
    }

    private void releaseGameplayInputs() {
        pointerToOwner.clear();
        resetStick(leftStick);
        resetStick(rightStick);
        releaseList(combatButtons);
        releaseList(menuButtons);
        for (Button b : topButtons) {
            if (b.type != ActionType.UI_ACTION && b.holdCount > 0) {
                dispatchButton(b, false);
                b.holdCount = 0;
            }
        }
        invalidate();
    }

    public void releaseAllInputs() {
        clearDrag();
        pointerToOwner.clear();
        resetStick(leftStick);
        resetStick(rightStick);
        releaseList(combatButtons);
        releaseList(topButtons);
        releaseList(menuButtons);
        releaseList(settingsButtons);
        if (hiddenPillButton != null) hiddenPillButton.holdCount = 0;
        invalidate();
    }

    private static void safeNativeButton(int btn, boolean pressed) {
        try {
            CrusaderActivity.nativePadButton(btn, pressed);
        } catch (UnsatisfiedLinkError ignored) {
        }
    }

    private static void safeNativeAxis(int axis, int value) {
        try {
            CrusaderActivity.nativePadAxis(axis, value);
        } catch (UnsatisfiedLinkError ignored) {
        }
    }

    private boolean handleEditTouch(MotionEvent event) {
        int action = event.getActionMasked();
        int idx = event.getActionIndex();
        int pid = event.getPointerId(idx);
        float x = event.getX(idx);
        float y = event.getY(idx);

        switch (action) {
            case MotionEvent.ACTION_DOWN:
            case MotionEvent.ACTION_POINTER_DOWN:
                // 1. Settings panel buttons
                for (int i = 0; i < settingsButtons.size(); i++) {
                    Button sb = settingsButtons.get(i);
                    if (sb.rect.contains(x, y)) {
                        pointerToOwner.put(pid, BASE_SETTINGS + i);
                        pressButton(sb);
                        return true;
                    }
                }
                // 2. Top bar EDIT / HIDE
                for (int i = 0; i < topButtons.size(); i++) {
                    Button tb = topButtons.get(i);
                    if (tb.type == ActionType.UI_ACTION && tb.rect.contains(x, y)) {
                        pointerToOwner.put(pid, BASE_TOP + i);
                        pressButton(tb);
                        return true;
                    }
                }
                if (settingsPanelRect.contains(x, y)) return true;

                // 3. Pick a combat button or stick to drag
                if (dragPointerId < 0) {
                    for (Button b : combatButtons) {
                        if (b.draggable && b.rect.contains(x, y)) {
                            dragPointerId = pid;
                            dragButton = b;
                            dragOffsetX = x - b.rect.centerX();
                            dragOffsetY = y - b.rect.centerY();
                            return true;
                        }
                    }
                    if (leftStick.containsResting(x, y)) {
                        dragPointerId = pid;
                        dragStick = leftStick;
                        dragOffsetX = x - leftStick.restCx;
                        dragOffsetY = y - leftStick.restCy;
                        return true;
                    }
                    if (rightStick.containsResting(x, y)) {
                        dragPointerId = pid;
                        dragStick = rightStick;
                        dragOffsetX = x - rightStick.restCx;
                        dragOffsetY = y - rightStick.restCy;
                        return true;
                    }
                }
                return true;

            case MotionEvent.ACTION_MOVE:
                if (dragPointerId >= 0) {
                    int pi = event.findPointerIndex(dragPointerId);
                    if (pi >= 0) {
                        float mx = event.getX(pi) - dragOffsetX;
                        float my = event.getY(pi) - dragOffsetY;
                        int w = getWidth();
                        int h = getHeight();
                        if (dragButton != null) {
                            float hw = dragButton.rect.width() * 0.5f;
                            float hh = dragButton.rect.height() * 0.5f;
                            float cx = clampf(mx, hw + 4f, w - hw - 4f);
                            float cy = clampf(my, hh + 4f, h - hh - 4f);
                            dragButton.rect.set(cx - hw, cy - hh, cx + hw, cy + hh);
                            invalidate();
                        } else if (dragStick != null) {
                            dragStick.restCx = clampf(mx, dragStick.radius + 8f, w - dragStick.radius - 8f);
                            dragStick.restCy = clampf(my, dragStick.radius + 8f, h - dragStick.radius - 8f);
                            dragStick.activeCx = dragStick.restCx;
                            dragStick.activeCy = dragStick.restCy;
                            invalidate();
                        }
                    }
                }
                return true;

            case MotionEvent.ACTION_UP:
            case MotionEvent.ACTION_POINTER_UP:
                if (pid == dragPointerId) {
                    if (dragButton != null) {
                        saveCoord(dragButton.id, dragButton.rect.centerX(), dragButton.rect.centerY());
                    } else if (dragStick != null) {
                        saveCoord(dragStick.id, dragStick.restCx, dragStick.restCy);
                    }
                    clearDrag();
                    return true;
                }
                int owner = pointerToOwner.get(pid, OWNER_NONE);
                if (owner != OWNER_NONE) {
                    pointerToOwner.delete(pid);
                    releaseByOwner(owner);
                }
                return true;

            case MotionEvent.ACTION_CANCEL:
                clearDrag();
                releaseAllInputs();
                return true;

            default:
                return true;
        }
    }

    private void releaseByOwner(int owner) {
        if (owner == OWNER_LEFT_STICK) {
            resetStick(leftStick);
            invalidate();
        } else if (owner == OWNER_RIGHT_STICK) {
            resetStick(rightStick);
            invalidate();
        } else if (owner == BASE_HIDDEN_PILL) {
            if (hiddenPillButton != null) releaseButton(hiddenPillButton);
        } else if (owner >= BASE_SETTINGS && owner - BASE_SETTINGS < settingsButtons.size()) {
            releaseButton(settingsButtons.get(owner - BASE_SETTINGS));
        } else if (owner >= BASE_MENU && owner - BASE_MENU < menuButtons.size()) {
            releaseButton(menuButtons.get(owner - BASE_MENU));
        } else if (owner >= BASE_TOP && owner - BASE_TOP < topButtons.size()) {
            releaseButton(topButtons.get(owner - BASE_TOP));
        } else if (owner >= BASE_COMBAT && owner - BASE_COMBAT < combatButtons.size()) {
            releaseButton(combatButtons.get(owner - BASE_COMBAT));
        }
    }

    @Override
    public boolean onTouchEvent(MotionEvent event) {
        if (editMode) return handleEditTouch(event);

        int action = event.getActionMasked();
        int idx = event.getActionIndex();
        int pid = event.getPointerId(idx);

        switch (action) {
            case MotionEvent.ACTION_DOWN:
            case MotionEvent.ACTION_POINTER_DOWN: {
                float x = event.getX(idx);
                float y = event.getY(idx);

                if (hidden) {
                    if (hiddenPillButton != null && hiddenPillButton.rect.contains(x, y)) {
                        pointerToOwner.put(pid, BASE_HIDDEN_PILL);
                        pressButton(hiddenPillButton);
                        return true;
                    }
                    return pointerToOwner.size() > 0;
                }

                // 1. Top bar
                for (int i = 0; i < topButtons.size(); i++) {
                    Button b = topButtons.get(i);
                    if (!inPlay && b.combatOnly) continue;
                    if (b.rect.contains(x, y)) {
                        pointerToOwner.put(pid, BASE_TOP + i);
                        pressButton(b);
                        return true;
                    }
                }

                if (!inPlay) {
                    // 2a. Menu / Shop / Keypad navigation controls
                    for (int i = 0; i < menuButtons.size(); i++) {
                        Button b = menuButtons.get(i);
                        if (b.rect.contains(x, y)) {
                            pointerToOwner.put(pid, BASE_MENU + i);
                            pressButton(b);
                            return true;
                        }
                    }
                    // Let open-area taps fall through to SDL2 (keypads, shop items, sliders)
                    return pointerToOwner.size() > 0;
                }

                // 2b. Combat buttons take priority over floating stick zones
                for (int i = 0; i < combatButtons.size(); i++) {
                    Button b = combatButtons.get(i);
                    if (b.rect.contains(x, y)) {
                        pointerToOwner.put(pid, BASE_COMBAT + i);
                        pressButton(b);
                        return true;
                    }
                }

                // 3. Floating Left (Move) & Right (Aim) thumbstick zones
                int w = getWidth();
                int h = getHeight();
                boolean inLeftZone = leftStick.containsResting(x, y) || (x < w * 0.46f && y > topBarBottom);
                boolean inRightZone = rightStick.containsResting(x, y) || (x > w * 0.54f && y > topBarBottom);

                if (leftStick.pointerId < 0 && inLeftZone) {
                    leftStick.pointerId = pid;
                    leftStick.activeCx = clampf(x, leftStick.radius + 8f, w - leftStick.radius - 8f);
                    leftStick.activeCy = clampf(y, leftStick.radius + 8f, h - leftStick.radius - 8f);
                    pointerToOwner.put(pid, OWNER_LEFT_STICK);
                    sendStick(leftStick, x, y);
                    return true;
                }
                if (rightStick.pointerId < 0 && inRightZone) {
                    rightStick.pointerId = pid;
                    rightStick.activeCx = clampf(x, rightStick.radius + 8f, w - rightStick.radius - 8f);
                    rightStick.activeCy = clampf(y, rightStick.radius + 8f, h - rightStick.radius - 8f);
                    pointerToOwner.put(pid, OWNER_RIGHT_STICK);
                    sendStick(rightStick, x, y);
                    return true;
                }

                return pointerToOwner.size() > 0;
            }

            case MotionEvent.ACTION_MOVE: {
                if (pointerToOwner.size() == 0) return false;
                for (int i = 0; i < event.getPointerCount(); i++) {
                    int movePid = event.getPointerId(i);
                    int owner = pointerToOwner.get(movePid, OWNER_NONE);
                    if (owner == OWNER_LEFT_STICK) {
                        sendStick(leftStick, event.getX(i), event.getY(i));
                    } else if (owner == OWNER_RIGHT_STICK) {
                        sendStick(rightStick, event.getX(i), event.getY(i));
                    }
                }
                return true;
            }

            case MotionEvent.ACTION_UP:
            case MotionEvent.ACTION_POINTER_UP: {
                int owner = pointerToOwner.get(pid, OWNER_NONE);
                if (owner != OWNER_NONE) {
                    pointerToOwner.delete(pid);
                    releaseByOwner(owner);
                }
                return true;
            }

            case MotionEvent.ACTION_CANCEL:
                releaseAllInputs();
                return true;

            default:
                return false;
        }
    }

    @Override
    public void onWindowFocusChanged(boolean hasWindowFocus) {
        super.onWindowFocusChanged(hasWindowFocus);
        if (!hasWindowFocus) releaseAllInputs();
    }

    @Override
    protected void onDetachedFromWindow() {
        releaseAllInputs();
        super.onDetachedFromWindow();
    }
}
