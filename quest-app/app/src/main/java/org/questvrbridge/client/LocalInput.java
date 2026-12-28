package org.questvrbridge.client;

import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Context;
import android.os.SystemClock;
import android.view.KeyEvent;
import android.webkit.WebView;
import android.widget.EditText;

/** VRmin OS: lo que escribís con el teclado del visor, en un campo del Quest (una nota, la dirección) o en una página web. */
final class LocalInput {
    /** Dónde escribió el teclado la última vez (una nota, la dirección o la página): ahí escribe el teclado de la Mac. */
    static KeyboardUi.Target last;
    /** Escribe en un campo de texto. enter: qué hacer con «⏎» (null: salto de línea). */
    static KeyboardUi.Target edit(EditText e, Runnable enter) {
        return new KeyboardUi.Target() {
            @Override public void text(String t) {
                int a = Math.max(0, Math.min(e.getSelectionStart(), e.getSelectionEnd())), b = Math.max(0, Math.max(e.getSelectionStart(), e.getSelectionEnd()));
                e.getText().replace(a, b, t);
                e.setSelection(Math.min(e.length(), a + t.length()));   // (el cursor, después de lo escrito: si no, la letra quedaba seleccionada)
            }
            @Override public void key(String k, String... mods) {
                boolean cmd = mods.length > 0 && "cmd".equals(mods[0]);
                int a = Math.max(0, Math.min(e.getSelectionStart(), e.getSelectionEnd())), b = Math.max(0, Math.max(e.getSelectionStart(), e.getSelectionEnd()));
                ClipboardManager cb = (ClipboardManager) e.getContext().getSystemService(Context.CLIPBOARD_SERVICE);
                if (cmd) {
                    switch (k) {
                        case "a": e.selectAll(); return;
                        case "c": case "x":
                            if (b > a) cb.setPrimaryClip(ClipData.newPlainText("texto", e.getText().subSequence(a, b)));
                            if (k.equals("x") && b > a) e.getText().delete(a, b);
                            return;
                        case "v": {
                            ClipData d = cb.getPrimaryClip();
                            if (d != null && d.getItemCount() > 0) {
                                CharSequence p = d.getItemAt(0).coerceToText(e.getContext());
                                e.getText().replace(a, b, p);
                                e.setSelection(Math.min(e.length(), a + p.length()));
                            }
                            return;
                        }
                        default: return;
                    }
                }
                switch (k) {
                    case "delete": if (b > a) e.getText().delete(a, b); else if (a > 0) e.getText().delete(a - 1, a); return;
                    case "return": if (enter != null) enter.run(); else e.getText().replace(a, b, "\n"); return;
                    case "tab": e.getText().replace(a, b, "\t"); return;
                    case "left": e.setSelection(Math.max(0, a - 1)); return;
                    case "right": e.setSelection(Math.min(e.length(), b + 1)); return;
                    default:
                }
            }
        };
    }

    /** Escribe en el campo que tenga el foco dentro de una página web. */
    static KeyboardUi.Target web(WebView w) {
        return new KeyboardUi.Target() {
            @Override public void text(String t) {
                w.evaluateJavascript("document.execCommand('insertText', false, " + org.json.JSONObject.quote(t) + ")", null);
            }
            @Override public void key(String k, String... mods) {
                boolean cmd = mods.length > 0 && "cmd".equals(mods[0]);
                if (cmd) {
                    // copiar, cortar y pegar van por el portapapeles del sistema (y de ahí a la Mac): la página sola no puede
                    ClipboardManager cb = (ClipboardManager) w.getContext().getSystemService(Context.CLIPBOARD_SERVICE);
                    if (k.equals("c") || k.equals("x")) {
                        w.evaluateJavascript("(function(){var e=document.activeElement;if(e&&(e.tagName==='INPUT'||e.tagName==='TEXTAREA')&&e.selectionEnd>e.selectionStart)"
                                + "return e.value.substring(e.selectionStart,e.selectionEnd);return String(window.getSelection());})()", v -> {
                            try {
                                String t = (String) new org.json.JSONTokener(v).nextValue();
                                if (t.isEmpty()) return;
                                cb.setPrimaryClip(ClipData.newPlainText("texto", t));
                                if (k.equals("x")) w.evaluateJavascript("document.execCommand('delete')", null);
                            } catch (Exception e) { OsLog.fallo(e); }
                        });
                        return;
                    }
                    if (k.equals("v")) {
                        ClipData d = cb.getPrimaryClip();
                        if (d != null && d.getItemCount() > 0) text(d.getItemAt(0).coerceToText(w.getContext()).toString());
                        return;
                    }
                    String c = k.equals("a") ? "selectAll" : k.equals("z") ? "undo" : null;
                    if (c != null) w.evaluateJavascript("document.execCommand('" + c + "')", null);
                    return;
                }
                int code;
                switch (k) {
                    case "delete": code = KeyEvent.KEYCODE_DEL; break;
                    case "return": code = KeyEvent.KEYCODE_ENTER; break;
                    case "tab": code = KeyEvent.KEYCODE_TAB; break;
                    case "escape": code = KeyEvent.KEYCODE_ESCAPE; break;
                    case "left": code = KeyEvent.KEYCODE_DPAD_LEFT; break;
                    case "right": code = KeyEvent.KEYCODE_DPAD_RIGHT; break;
                    case "up": code = KeyEvent.KEYCODE_DPAD_UP; break;
                    case "down": code = KeyEvent.KEYCODE_DPAD_DOWN; break;
                    default: return;
                }
                long now = SystemClock.uptimeMillis();
                w.dispatchKeyEvent(new KeyEvent(now, now, KeyEvent.ACTION_DOWN, code, 0));
                w.dispatchKeyEvent(new KeyEvent(now, now, KeyEvent.ACTION_UP, code, 0));
            }
        };
    }

    private LocalInput() { }
}
