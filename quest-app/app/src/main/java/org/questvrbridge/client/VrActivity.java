package org.questvrbridge.client;

import android.app.NativeActivity;
import android.app.Presentation;
import android.content.Context;
import android.graphics.Color;
import android.graphics.drawable.ColorDrawable;
import android.hardware.display.DisplayManager;
import android.hardware.display.VirtualDisplay;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.view.InputDevice;
import android.view.MotionEvent;
import android.view.Surface;
import android.view.View;
import android.widget.LinearLayout;
import android.widget.FrameLayout;
import android.view.ViewGroup;
import android.widget.TextView;

import java.util.HashMap;
import java.util.Map;

/**
 * Sala VR: la parte nativa (OpenXR) dibuja la habitación, la TV y las ventanas flotantes.
 * Lo que se ve en la TV (el mismo menú de la ventana del Quest) y en cada ventana es interfaz de Android
 * dibujada en una pantalla virtual; el puntero de los controles llega desde la parte nativa.
 */
public class VrActivity extends NativeActivity implements MenuUi.Host {
    static { System.loadLibrary("qvbclient"); }

    static native Surface nativeCreatePanel(int id, int w, int h, float meters, boolean tv);
    static native void nativeDestroyPanel(int id);
    static native void nativeSend(String json);
    static native void nativeMouseGrab(int id);   // VRmin OS: esa ventana queda agarrada por el mouse hasta soltar el botón
    static native void nativeExitVR();
    static native void nativeSet3DMode(int mode);
    static native void nativeSetHandModel(int model);
    static native void nativeSetHandColor(int color);
    static native void nativeSetLaser(int color, float gain);
    static native void nativeSetWatch(boolean on);
    static native void nativeSetTimeZone(int minutes);
    static native void nativeSetWristFollow(boolean follow);
    static native void nativeSetPointClickable(boolean on);
    static native void nativeSwipePanel(int id);   // la ventana que usa el deslizar a los costados del trackpad (-1: ninguna)
    static native void nativeUiTick();
    static native void nativeSetRealHands(boolean on);
    static native void nativeSetCameraAllowed(boolean on);
    static native void nativeSetHandSat(float sat);
    static native void nativeSetEdgeSoft(float v);
    static native void nativeToggleInputLock();
    static native void nativeSetPanelInGame(int id, boolean on);
    static native void nativeSetGameHands(boolean on);
    static native void nativeCloseGameMenu();
    static native String nativeLayoutSlot(int op,int id,String value);
    private native String nativeUndo();   // (VRmin OS: ⌘Z)
    static native void nativeSetSpatialAudio(boolean on);
    static native void nativeSetVersion(String v);
    static native void nativeSetCrashFile(String path);
    static native void nativeSetMicAllowed(boolean ok);
    static native void nativeSetCrashNote(String note);
    static native void nativeSetHandGestures(boolean on);
    static native void nativeSetHeight(float m);
    static native void nativeSetHandMove(boolean on);
    static native void nativeRecenter();
    static native void nativeSetFrameGen(int mode);
    static native void nativeSetLaserNoTouch(boolean on);
    static native void nativeSetPortal(boolean on);
    static native void nativeSetImage(float b, float c, float s, float sharp, float warm);
    static native void nativeLiveVR(boolean lock, boolean mixed, boolean companion);
    static native void nativeSetSgsr(boolean on);
    static native void nativeSetHud(int id);
    static native void nativeSizePanel(int id, float factor);
    static native String nativeStats();
    static native String nativeWidgetStats();
    static native void nativeSetMenuAtDock(boolean on);
    static native void nativeSetClosable(int id, boolean on);
    static native void nativeSetCorner(int id, float px);
    static native void nativeWindowsAway(boolean on);
    static native void nativeSetSpatial(int id, java.nio.ByteBuffer rgba, int w, int h, byte[] depth, int dw, int dh, float x0, float y0, float x1, float y1);
    static native void nativeSetLayoutFile(String path);
    static native void nativeRestorePanel(int id);
    static native void nativeSetGaze(boolean on);
    static native void nativeSetFxDot(int id, boolean on);
    static native void nativeSetMacScreen(int id);
    static native String nativePowerInfo();          // VRmin OS: qué está prendido ahora (para el registro de la batería)   // VRmin OS: el láser no toca esta pantalla de la Mac   // VRmin OS: el puntito de los efectos (3D y curva)   // VRmin OS: mirar y pellizcar   // VRmin OS: al volver a entrar, la ventana vuelve donde la dejaste
    static native void nativeSet3DStrength(float s);
    static native void nativeSetLeds(boolean on);
    static native void nativeSetLight(float g);
    static native void nativeAttachPanel(int child, int parent);
    static native void nativeSetDock(int id, int dock);
    static native void nativeSwapEyes(int id, boolean on);
    static native void nativeSetZoom(int id, float z);
    static native String nativeFovCenters();
    static native void nativeSetPanelNoTouch(int id, boolean on);
    static native void nativeSetHandTracking(boolean on);
    static native void nativeScalePanel(int id, float f);
    static native void nativeResetPanel(int id);
    static native void nativeSetFollow(int id, boolean on);
    static native void nativeSetUsbNet(long handle, String ifname);
    static native void nativeSetHandAngles(float pitchL, float rollL, float pitchR, float rollR);
    static native void nativeHandCalibrate();
    static native float[] nativeHandCalResult();
    static native void nativeSetHandCal(float[] q);
    static native void nativeSetKeyboardAnchor(int id);
    static native void nativeSetVigia(boolean on);
    static native void nativeGameRecenter();
    static native void nativeVigiaCalibrate();
    static native void nativeSetVigiaHeight(float m);
    static native void nativeSetCableOnly(boolean on);
    static native void nativeSetGestureMap(int profile, int hand, int[] map);
    /// Modo Centinela: el visor apoyado en el escritorio te mira y sigue los controles; el juego se ve en la Mac
    static volatile boolean vigiaOn = false;
    static volatile long vigiaSince = 0;
    static volatile boolean macVigia = false;
    @Override protected void onNewIntent(android.content.Intent i) {
        super.onNewIntent(i);
        setIntent(i);
        String m = i.getStringExtra("mac");
        if (m != null && !m.isEmpty() && (Link.I.target() == null || !m.equals(Link.I.target().name))) Link.I.connectTo(new Link.Mac(m, "", 9100));
        if (i.getBooleanExtra("vigia", false)) setVigia(true);
    }
    static void setVigia(boolean on) { vigiaOn = on; vigiaSince = SystemClock.uptimeMillis(); nativeSetVigia(on); }
    static native void nativeSetLocomotion(int turnMode, int snapDeg, int turnSpeed, int moveMode, float moveSpeed, boolean vignette);
    static native void nativeCurvePanel(int id);
    static native void nativeSetCurve(int id, float amount);
    static native float nativeGetCurve(int id);   // VRmin OS: la curva de ahora (0–1)
    static native void nativeSetNativeMon(boolean on);
    static native void nativeSetDockAt(int id, int at);   // VRmin OS: un consejo pegado a una parte de una ventana   // VRmin OS: el monitor virtual, decodificado en el visor
    private static native void nativeExpandNotice();
    private static native int nativeArcCount();
    private static native void nativeArcStep(int direction);
    private static native void nativeGameTiming(boolean start);
    private static native void nativeRememberStation(boolean closing);
    private static native boolean nativeWallPin(int mode);
    private static native boolean nativeMacPin(int mode);
    private static native void nativeMacTiming(boolean start);
    private final long activityStartMs = SystemClock.elapsedRealtime();
    private final java.util.concurrent.atomic.AtomicBoolean foundMac = new java.util.concurrent.atomic.AtomicBoolean();
    private long macTapTime;
    static native void nativeConnectTo(String name);
    static native void nativeDisconnect();
    static native boolean nativeToggleCinema();
    static native boolean nativeCinemaActive();
    static native void nativeSetEnvironment(int e);
    static native void nativeSetEyeAllowed(boolean on);   // Quest Pro: permiso para seguir los ojos
    static native void nativeSetDialogUnder(int id);
    // Pico (de EugeneVM, #42): juegos en realidad mixta
    static native void nativeSetMr(boolean on, int r, int g, int b, float sim, float soft, float spill, float opa);
    static native boolean nativeIsPico();
    /// Los ajustes de realidad mixta se muestran solo en Pico (el visor mezcla él solo con el cuarto real).
    /// El hilo nativo puede tardar en averiguarlo: mientras sea falso se vuelve a preguntar.
    private static boolean pico = false;
    static boolean isPico() { if (!pico) pico = nativeIsPico(); return pico; }
    /// Juegos en realidad mixta: el mismo color de fondo se pone en el juego y acá
    static void applyMr(android.content.SharedPreferences pr) {
        int rgb = pr.getInt("mrColor", 0x00FF00);
        nativeSetMr(pr.getBoolean("mrOn", false), (rgb >> 16) & 255, (rgb >> 8) & 255, rgb & 255,
                pr.getInt("mrSim", 10) * 0.003f, pr.getInt("mrSoft", 7) * 0.003f, pr.getInt("mrSpill", 80) * 0.01f, pr.getInt("mrOpa", 100) * 0.01f);
    }      // la ventanita de aviso va debajo de esa pantalla (0: delante tuyo)
    static native String nativeXrExtensions();             // (las extensiones de OpenXR del visor, para el registro)
    static native int[] nativeControllerBattery();        // la batería de los controles: izq, der (-1: no se sabe), cargando izq, der, si el Quest la cuenta
    static native void nativeSetEnvBlend(float b);
    static native void nativeSetEnvDim(float b);
    static native void nativePlaceSound(int volume);   // el sonido de los espacios
    static native void nativeSetFreeform(int id, int cw, int ch);
    static native void nativeSetCrop(int id, int cw, int ch, float widthM, float curve);
    static native float nativePanelHeight(int id);
    static native void nativePrepareDisplaySwap(int id);
    /// VRmin OS: el mouse de la Mac en el visor (4: se cerró la pantalla de la Mac; lo demás llega directo a la parte nativa)
    static native void nativeMouse(int kind, float a, float b);
    static native void nativeSetLoading(boolean on);
    private static native void nativeLoadingBar(float x, float y, float w, float h);
    static native void nativeDeskRect(boolean visible, float x0, float y0, float x1, float y1);
    static native int nativeDeskStatus();
    static native void nativeSetNativeDesk(boolean on);   // la pantalla de la Mac de VRmin OS la decodifica el código nativo
    static native void nativeKeyboardView(int mode,boolean wide,boolean manual);
    static native int nativePlaceKeyboard(boolean arm);
    // One sheet shared by Settings, the window inspector and the quick controls.
    static void keyboardOptions(Context c, android.widget.LinearLayout body,
                                android.content.SharedPreferences prefs, Runnable redraw) {
        boolean en=I18n.english(), manual=prefs.getBoolean("kbManual",false);
        int mode=Math.max(0,Math.min(3,prefs.getInt("physicalKeyboard",0)));
        android.widget.LinearLayout list=OsScreens.group(c);
        body.addView(list,OsScreens.fullRow(c,0));
        class Options {
            TextView line(String label,String icon) {
                TextView t=OsScreens.text(c,label,16,true);
                t.setGravity(android.view.Gravity.CENTER_VERTICAL);
                t.setMinHeight(Ui.dp(c,44));
                t.setPadding(Ui.dp(c,12),0,Ui.dp(c,10),0);
                if(icon!=null) Ui.leadingIcon(t,icon,19,WidgetKit.accentInk());
                return t;
            }
            void add(String label,String icon,String[] names,int current,java.util.function.IntConsumer choose) {
                android.widget.LinearLayout row=new android.widget.LinearLayout(c);
                row.setGravity(android.view.Gravity.CENTER_VERTICAL);
                row.addView(line(label,icon),new android.widget.LinearLayout.LayoutParams(0,-2,1));
                TextView value=line(names[current],null);
                value.setTextColor(WidgetKit.sub());
                value.setCompoundDrawablesWithIntrinsicBounds(null,null,Icons.of(c,"chevron",15,WidgetKit.sub()),null);
                value.setCompoundDrawablePadding(Ui.dp(c,8));
                row.addView(value);
                row.setBackground(OsScreens.actionSurface(c,false));
                row.setContentDescription(label+", "+names[current]);
                row.setOnClickListener(v->{
                    list.removeAllViews();
                    TextView back=line(label,"back");
                    back.setOnClickListener(view->redraw.run());
                    list.addView(back);
                    for(int i=0;i<names.length;i++) {
                        final int index=i;
                        list.addView(OsScreens.divider(c));
                        TextView item=line(names[i],null);
                        item.setSelected(i==current);
                        if(i==current) {
                            item.setTextColor(WidgetKit.accentInk());
                            item.setCompoundDrawablesWithIntrinsicBounds(null,null,Icons.of(c,"check",20,WidgetKit.accentInk()),null);
                        }
                        item.setOnClickListener(view->{choose.accept(index);applyKeyboardView(prefs);redraw.run();});
                        list.addView(item);
                    }
                });
                list.addView(row);
            }
        }
        Options picker=new Options();
        picker.add(en?"Visibility":"Visibilidad","keyboard",
            en?new String[]{"Automatic","While typing","Always","Hidden"}:
               new String[]{"Automática","Al escribir","Siempre","Oculto"},mode,
            i->prefs.edit().putInt("physicalKeyboard",i).apply());
        if(mode==3) return;
        list.addView(OsScreens.divider(c));
        picker.add(en?"Placement":"Posición","hand",en?new String[]{"Automatic","Manual"}:new String[]{"Automática","Manual"},
            manual?1:0,i->prefs.edit().putBoolean("kbManual",i==1).apply());
        list.addView(OsScreens.divider(c));
        String wide=en?"Wider view":"Ampliar zona";
        View toggle=OsScreens.toggle(c,prefs.getBoolean("keyboardWide",false),on->{
            prefs.edit().putBoolean("keyboardWide",on).apply(); applyKeyboardView(prefs);
        });
        toggle.setContentDescription(wide);
        list.addView(OsScreens.item(c,wide,toggle));
        if(!manual) return;
        android.widget.LinearLayout card=OsScreens.row(c);
        card.setPadding(Ui.dp(c,12),Ui.dp(c,6),Ui.dp(c,10),Ui.dp(c,6));
        android.widget.LinearLayout stack=new android.widget.LinearLayout(c);
        stack.setOrientation(android.widget.LinearLayout.VERTICAL);
        TextView status=OsScreens.text(c,"",15,true);
        status.setAccessibilityLiveRegion(View.ACCESSIBILITY_LIVE_REGION_POLITE);
        stack.addView(status);
        android.widget.ProgressBar progress=new android.widget.ProgressBar(c,null,android.R.attr.progressBarStyleHorizontal);
        progress.setProgressTintList(android.content.res.ColorStateList.valueOf(WidgetKit.accentInk()));
        progress.setMax(100);
        stack.addView(progress,-1,Ui.dp(c,8));
        card.addView(stack,new android.widget.LinearLayout.LayoutParams(0,-2,1));
        TextView place=OsScreens.button(c,en?"Reposition":"Reubicar",false,v->nativePlaceKeyboard(true));
        card.addView(place);
        list.addView(card,OsScreens.fullRow(c,4));
        status.post(new Runnable(){
            int last=-1;
            public void run(){
                if(!status.isAttachedToWindow())return;
                int raw=isGamingForSettings()?0:nativePlaceKeyboard(false);
                int state=raw>=100?2:raw;
                if(last!=state){
                    last=state;
                    status.setText(state==3?(en?"Keyboard placed":"Teclado ubicado"):
                        state==2?(en?"Hold both hands still…":"Mantené las dos manos quietas…"):
                        state==0?(en?"Open the Mac screen first":"Primero abrí la pantalla de la Mac"):
                        (en?"Rest both hands on the keys for 2 seconds":"Apoyá las dos manos sobre las teclas durante 2 segundos"));
                    Ui.leadingIcon(status,state==3?"check":state==0?"keyboard":"hand",22,WidgetKit.accentInk());
                    place.setVisibility(state==3?View.VISIBLE:View.GONE);
                    progress.setVisibility(state==1 || state==2?View.VISIBLE:View.GONE);
                }
                progress.setProgress(state==2?raw-100:0);
                status.postDelayed(this,state==2?80:state==3?800:200);
            }
        });
    }
    static void applyKeyboardView(android.content.SharedPreferences pr) {
        nativeKeyboardView(pr.getInt("physicalKeyboard",0),pr.getBoolean("keyboardWide",false),pr.getBoolean("kbManual",false));
    }
    static String keyboardTitle() { return I18n.english()?"Show keyboard":"Mostrar teclado"; }
    static native void nativeTyping();   // VRmin OS: escribiendo en el teclado de la Mac (se ve tu teclado real)
    static native void nativeVisuals(boolean quiet, boolean glow, boolean mirror);
    static void applyVisuals(android.content.SharedPreferences prefs) {
        nativeVisuals(prefs.getBoolean("quietMotion",false),prefs.getBoolean("screenGlow",false),
                      prefs.getBoolean("lakeEcho",true));
    }
    static native int nativeFocus(int id,int strength);
    static native void nativeWorkspace(int strength,boolean rest);
    static void applyWorkspace(android.content.SharedPreferences prefs) {
        nativeFocus(-2,prefs.getInt("focusStrength",65));
        nativeWorkspace(0,
                        prefs.getBoolean("readingRest",true));
    }
    static int spaceDim(android.content.SharedPreferences prefs,int place) {
        int global=prefs.getInt("envDim",100);
        return prefs.getBoolean("spaceDim",false) ? prefs.getInt("envDim."+place,global) : global;
    }
    static native void nativeDistanceScale(boolean on);
    static native void nativeGlassTint(int rgb);
    static native void nativePlaceOptions(int env, boolean motion, boolean lights);
    static native void nativeAuroraTime(int minute);
    static native void nativeSirocoTime(int minute);
    static native void nativeCuevaTime(int minute);
    static native void nativeCiudadTime(int minute);
    static native void nativeEstudioTime(int minute);
    static native void nativeTrenTime(int minute);
    static native void nativeTurnPlace();
    private int manualTime() {
        return prefs().getInt("auroraMinute",prefs().getBoolean("auroraDay",false)?720:0);
    }
    private static final int SIROCO_DUSK=18*60+24;   // (con el sol bajo, entre los monolitos)
    private static final int CUEVA_DUSK=18*60+30;    // (el sol entra por la boca)
    private static final int CIUDAD_NIGHT=20*60+35;  // (de noche, con todo prendido)
    private static final int ESTUDIO_DUSK=20*60;     // (anochece y llueve)
    private static final int TREN_DUSK=18*60+36;     // (el sol bajo, sobre las lomas)
    private final Runnable solarClock = new Runnable() {
        public void run() {
            if(isDestroyed() || isFinishing()) return;
            boolean auto=prefs().getBoolean("auroraAuto",false);
            nativeAuroraTime(auto ? HomeUi.localMinute() : manualTime());
            boolean sand=prefs().getBoolean("sirocoAuto",false);
            nativeSirocoTime(sand ? HomeUi.localMinute() : prefs().getInt("sirocoMinute",SIROCO_DUSK));
            boolean cave=prefs().getBoolean("cuevaAuto",false);
            nativeCuevaTime(cave ? HomeUi.localMinute() : prefs().getInt("cuevaMinute",CUEVA_DUSK));
            boolean city=prefs().getBoolean("ciudadAuto",false);
            nativeCiudadTime(city ? HomeUi.localMinute() : prefs().getInt("ciudadMinute",CIUDAD_NIGHT));
            boolean studio=prefs().getBoolean("estudioAuto",false);
            nativeEstudioTime(studio ? HomeUi.localMinute() : prefs().getInt("estudioMinute",ESTUDIO_DUSK));
            boolean train=prefs().getBoolean("trenAuto",false);
            nativeTrenTime(train ? HomeUi.localMinute() : prefs().getInt("trenMinute",TREN_DUSK));
            if(auto || sand || cave || city || studio || train) ui.postDelayed(this,60000L-System.currentTimeMillis()%60000L);
        }
    };
    private final EnergyHistory energyHistory=new EnergyHistory();
    private String batteryReading;
    static native void nativeSetSaver(boolean on);   // VRmin OS: ahorro de batería (fuera de los juegos, 72 Hz)
    static native void nativeSetPanel3D(int id, int mode, float strength);
    static native void nativePanelRect(int id, float x0, float y0, float x1, float y1);

    private static final int TV_ID = 1;
    private static final float DENSITY = 1.75f;   // píxeles por dp en las pantallas virtuales (nitidez: con 1,25 los menús y las apps se veían algo borrosos en el Quest 3)

    private final Handler ui = new Handler(Looper.getMainLooper());
    private final Map<Integer, Panel> panels = new HashMap<>();
    private final Map<Integer, Integer> toolbars = new HashMap<>();   // ventana -> su barra de botones
    private int nextToolbarId = 0x30000000;

    private static final class Panel {
        VirtualDisplay vd; Presentation pres; View root;
        MenuUi menu; WindowUi win; DeskUi desk;
        int d3Mode;                   // 3D de esta ventana: 0 apagado, 1 IA, 2 SBS, 3 arriba/abajo
        int d3Str = -1;               // su intensidad (-1: la general)
        int sizeP = -1;               // tamaño en % (0% = ×0,5 … 100% = ×2,5; -1: tamaño original = 25%)
        int curveP = 0;               // curva en % (0 = plana)
        Runnable hudPaint;            // (barras) repinta su botón de rendimiento
        boolean swapEyes;
        android.view.ViewTreeObserver.OnGlobalLayoutListener themeListener;
        int zoomP = 0;                // 3D real: cuánto se amplía el video (0 = su tamaño · 100 = ×4)
        boolean gameOnly;
        boolean inGame;               // se ve durante el juego (abierta desde el menú del juego)
        boolean paused;               // ventana de la sala pausada mientras hay un juego
        long downTime;
        View lifted;                  // lo que el láser tiene encima; null: nada que se pueda tocar
        int w, h;
        int cropW, cropH;             // VRmin OS: tamaño libre (lo que se ve, en píxeles, en el medio del panel)
        int shapeW, shapeH;           // (el tamaño de antes de que un video en pantalla completa le diera su forma)
        View cropView;                // (lo que se acomoda a ese tamaño)
    }

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        cleanStart = getIntent().getBooleanExtra("vrminCleanStart", false);
        I18n.init(this);
        Link.I.setContext(this);
        Link.I.useBridge(new Link.Bridge() {
            @Override public void send(String json) { nativeSend(json); }
            @Override public void connect(String name) { restoreTv = !getIntent().getBooleanExtra("vigia", false); nativeConnectTo(name); }
            @Override public void disconnect() { restoreTv = false; nativeDisconnect(); }
        });
        // La Mac que ya estaba elegida en la ventana del Quest (si hay)
        String mac = getIntent().getStringExtra("mac");
        if (mac != null && !mac.isEmpty()) Link.I.connectTo(new Link.Mac(mac, "", 9100));
        // «Solo Modo Centinela» desde VRmin Host (por el cable): la sala abre directo en el Modo Centinela
        if (getIntent().getBooleanExtra("vigia", false)) setVigia(true);
        // Tienda de Meta: sin compra verificada, la sala no abre
        Licencia.comprobar(this, (comprada, detalle) -> { if (!comprada) nativeExitVR(); });
        // VRmin OS: la pantalla principal de la Mac no se abre sola; aparece cuando te conectás a la Mac (o con «Mac» en el
        // dock). El menú va aparte, en su propio panel (el botón Inicio del dock).
        nativeSetLayoutFile(cleanStart ? "" : new java.io.File(getFilesDir(), "espacio.txt").getAbsolutePath());   // (dónde dejaste cada cosa en cada cuarto)
        Panos.tidy(this);
        // Arranca directo en el espacio de la última vez, entero (Aurora la primera vez; si estabas en tu cuarto, tu cuarto)
        int env0 = prefs().getInt("env", Panos.AURORA);
        if (env0 != Panos.ROOM && (!Panos.isPlace(env0) || !Panos.available(this, env0))) env0 = Panos.AURORA;   // (uno que ya no está)
        prefs().edit().putInt("env", env0).putInt("envBlend", 100).apply();
        if (Panos.isPlace(env0)) prefs().edit().putInt("lastPlace", env0).apply();
        WidgetKit.setAccent(prefs().getInt("accent", 0));   // VRmin OS: el color de todo (Ajustes › Apariencia)
        // El ahorro es una elección de esta sesión. Al volver desde pausa se conserva.
        if (state == null) prefs().edit().putBoolean("saver", false).apply();
        applyKeyboardView(prefs());
        nativePlaceOptions(Panos.ORBIT,prefs().getBoolean("orbitMotion",true),prefs().getBoolean("orbitLights",true));
        nativePlaceOptions(Panos.STUDIO,true,prefs().getBoolean("estudioLights",true));
        nativePlaceOptions(Panos.TRAIN,prefs().getBoolean("trenMotion",true),prefs().getBoolean("trenLights",true));
        applyWorkspace(prefs());
        applyVisuals(prefs());
        nativeDistanceScale(prefs().getBoolean("distanceScale",false));
        Theme.environment(this,prefs().getInt("env",3));
        solarClock.run();
        nativeSetSaver(prefs().getBoolean("saver", false));
        nativeSetGaze(prefs().getBoolean("gazePinch", false));
        applyMr(prefs());   // (Pico: juegos en realidad mixta)
        watchHeat();
        ui.post(powerSample);
        ui.post(currentTick);
        WidgetKit.light = prefs().getBoolean("lightTheme", false);   // VRmin OS: modo claro u oscuro (Ajustes › Apariencia)
        prefs().edit().putInt("laserCol", prefs().getInt("laserCol",prefs().getInt("accent", 0))).putBoolean("palmMenu", false).apply();   // (VRmin OS no usa el menú mirando la mano)
        new MenuUi(this, this, true).applyRoomSettings();   // (passthrough, manos, láser… sin esperar a la pantalla de la Mac)
        nativeSetEnvBlend(prefs().getInt("envBlend", 100) / 100f);
        nativePlaceSound(prefs().getInt("placeSound",40));
        loadClick();   // (VRmin OS: el clic de los botones)
        nativeSetSpatialAudio(prefs().getBoolean("spatialAudio", true));   // (VRmin OS: el sonido de la Mac, desde su pantalla)   // (la perilla: cuánto del ambiente se ve sobre tu cuarto)
        nativeSetEnvDim(spaceDim(prefs(),env0) / 100f);   // (el brillo del lugar y del cuarto)
        Panos.load(this, env0, null, () -> spaceFailed(Panos.AURORA));
        // Como en visionOS: con el mouse de la Mac en el visor, su teclado escribe en la ventana del visor que tocaste
        Link.vkey = o -> {
            if(!inGameNow && browser!=null && lastTouched==BROWSER_ID && o.optBoolean("cmd") && browser.shortcut(o.optString("text"))) return;
            nativeTyping();   // (escribiendo en una ventana del visor con el teclado de la Mac: también se ve tu teclado)
            // VRmin OS: ⌘Z sin un campo de texto abierto: deshace la última acción (mover, cambiar el tamaño, cerrar una ventana)
            if (o.optBoolean("cmd") && "z".equalsIgnoreCase(o.optString("text")) && KeyboardUi.local == null) {
                nativeLayoutSlot(5,0,null);
                String what = nativeUndo();
                OsLog.i(what.isEmpty() ? "Deshacer: no hay nada" : "Deshacer: " + what);
                return;
            }
            KeyboardUi.Target t = KeyboardUi.local != null ? KeyboardUi.local : LocalInput.last;
            if (t == null) return;
            boolean cmd = o.optBoolean("cmd");
            if (o.has("k")) { String k = o.optString("k"); if (k.equals("fdelete")) k = "delete"; if (cmd) t.key(k, "cmd"); else t.key(k); }
            else if (cmd) t.key(o.optString("text"), "cmd");
            else t.text(o.optString("text"));
        };
        startClipboard();
        Link.notif = this::showNotif;
        // VRmin OS: una ventana de la Mac arrastrada al visor: se abre su ventana (el motor la deja agarrada por el mouse)
        // VRmin OS: archivos que arrastraste desde el Finder: llegan a Archivos (si no estaba abierta, se abre agarrada por
        // el mouse, como una ventana de la Mac: la soltás donde quieras)
        Link.files = o -> {
            if ("drag".equals(o.optString("op"))) {
                boolean was = panels.containsKey(FILES_ID);
                if (!was) { bringApp(FILES_ID); nativeMouseGrab(FILES_ID); }
                FilesApp.receive(this, o);
            }
        };
        Link.tear = o -> {
            if (o.optBoolean("failed")) {
                int id = o.optInt("id");
                if (tornWins.contains(id)) closeWindow(id);
                return;
            }
            // (del mismo tamaño que tenía al lado de la pantalla de la Mac: su ancho, en la escala de esa pantalla en el visor)
            int w = o.optInt("w", 1200), h = o.optInt("h", 800), sh = o.optInt("sh", 0);
            float th = panels.containsKey(TV_ID) ? nativePanelHeight(TV_ID) : 0f;
            openWindow(o.optInt("id"), o.optString("app"), o.optString("title"), w, h, th > 0.2f && sh > 0 ? th * w / sh : 0f);
            tornWins.add(o.optInt("id"));
        };
        WidgetKit.opacity = prefs().getFloat("opacity", 0.66f);
        startWidgets();
        ui.postDelayed(this::chooseWorkspace,800);
        askCamera();
        applyLiveVR();
        nativeSetGameHands(prefs().getBoolean("gameHands", false));
        nativeSetHandGestures(prefs().getBoolean("handGestures", true));
        applyHandAngles();
        nativeSetHeight(MenuUi.effectiveHeight(prefs()));
        nativeSetVigiaHeight(MenuUi.vigiaHeight(prefs()));
        // Centro óptico de cada ojo (lo usa el foveated encoding): se guarda unos segundos después de entrar
        ui.postDelayed(() -> { try { prefs().edit().putString("fovCenters", nativeFovCenters()).apply(); } catch (Throwable e) { OsLog.fallo(e); } }, 6000);
        nativeSetCableOnly(prefs().getBoolean("cableOnly", false));
        applyGestures();
        nativeSetHandMove(prefs().getBoolean("handMove", true));
        nativeSetFrameGen(0);   // (generar cuadros: apagado; no mejoraba lo que se ve)
        setLocomotion();
        // Cable USB-C (Horizon OS 2.5+): si está, la Mac se encuentra y se conecta por ahí
        UsbLink.I.start(this, (h, ifn) -> nativeSetUsbNet(h, ifn));
        // Teclado: se abre solo cuando en la Mac hay un campo de texto activo (si está activado)
        Link.I.addListener(new Link.Listener() {
            @Override public void onState(org.json.JSONObject o) {
                // Modo Centinela cerrado desde la Mac (Esc o «Salir»)
                if (o != null && o.has("vigia")) {
                    // (solo si la Mac ya lo había mostrado: así no se apaga antes de que le llegue el aviso)
                    if (o.optBoolean("vigia")) macVigia = true;
                    else if (macVigia) { macVigia = false; if (vigiaOn) setVigia(false); }
                }
                // Otro juego: sus propios ángulos de las manos
                if (o != null) { String g = o.optString("gameName", ""); if (!g.equals(handGame)) { handGame = g; applyHandAngles(); } }
                if (o != null) { loading.onState(o); syncLiveVR(o.optJSONObject("liveVR")); }
                ui.post(() -> refreshApps());   // (VRmin OS: Juegos y Mac al día)
                if (inGameNow || o == null || !o.has("typing") || o.optBoolean("game")) return;
                boolean t = o.optBoolean("typing");
                if (t != lastTyping) {
                    lastTyping = t;
                    // Solo si recién tocaste una pantalla de la Mac (así no se abre solo al conectar, si el foco ya estaba en un texto)
                    long now = SystemClock.uptimeMillis();
                    boolean byClick = now - lastMacClick < 3000
                            && now - lastPanelOpen > 8000   // no al abrir una pantalla o ventana (ni al conectar)
                            && lastMacClick - lastPanelOpen > 1500;
                    if (t && byClick && prefs().getBoolean("kbAuto", true) && !panels.containsKey(KEYBOARD_ID)) { openKeyboard(lastMacPanel); kbAutoOpened = true; }
                    else if (!t && kbAutoOpened) closeKeyboard();
                }
            }
            @Override public void onConnection(boolean connected, String name) {
                if (!connected) { liveSent.clear(); mouseWarned = false; }
                lastPanelOpen = SystemClock.uptimeMillis();
                OsLog.i(connected ? "Mac conectada: " + name : "Mac desconectada");
                if (connected) {
                    if (macTapTime != 0) {
                        android.util.Log.i("VRmin", "Connect → enlace: " + (SystemClock.elapsedRealtime() - macTapTime) + " ms");
                        macTapTime = 0;
                    }
                    connectAt = 0;
                    if (pairMac != null) { pairMac = null; closePanel(DIALOG_ID); }
                    else if (dialogKind == 2) closePanel(DIALOG_ID);   // (la de «no responde», si quedó abierta)
                    prefs().edit().putString("lastMac", name).apply();
                }
                refreshApps();
                if (connected) runOnUiThread(VrActivity.this::restoreTvNow);
            }
            @Override public void onPairing(String mac, boolean wrong) { showPair(mac, wrong); }
        });
        try { nativeSetVersion(getPackageManager().getPackageInfo(getPackageName(), 0).versionName); } catch (Exception e) { OsLog.fallo(e); }
        crashReport();
        Link.macMusicChanged = this::onMacMusic;
        new Thread(this::checkUpdate, "vrmin-actualizacion").start();
    }

    // ------------------------------------------------------------------ versión nueva (#36)
    /// Si hay una versión más nueva de esta app en GitHub (beta si esta es una beta), un aviso una vez por versión.
    /// La instala VRmin Host por el cable: acá solo se avisa. Lo mismo que hace VRmin Host para sí misma (no manda nada).
    private void checkUpdate() {
        try {
            Thread.sleep(25000);   // (cuando ya te pusiste el visor y está todo abierto)
            String mine = getPackageManager().getPackageInfo(getPackageName(), 0).versionName;
            java.net.HttpURLConnection c = (java.net.HttpURLConnection) new java.net.URL("https://api.github.com/repos/thevermin/VRmin/releases?per_page=30").openConnection();
            c.setConnectTimeout(10000); c.setReadTimeout(10000);
            c.setRequestProperty("Accept", "application/vnd.github+json");
            if (c.getResponseCode() != 200) return;
            StringBuilder b = new StringBuilder();
            try (java.io.BufferedReader r = new java.io.BufferedReader(new java.io.InputStreamReader(c.getInputStream(), "UTF-8"))) {
                String l; while ((l = r.readLine()) != null) b.append(l);
            }
            org.json.JSONArray rels = new org.json.JSONArray(b.toString());
            java.util.regex.Pattern apk = java.util.regex.Pattern.compile("^VRmin-([0-9]+(?:\\.[0-9]+)+)\\.apk$");
            String stable = null, beta = null; boolean mineBeta = false;
            for (int i = 0; i < rels.length(); i++) {
                org.json.JSONObject r = rels.getJSONObject(i);
                if (r.optBoolean("draft")) continue;
                org.json.JSONArray as = r.optJSONArray("assets");
                for (int k = 0; as != null && k < as.length(); k++) {
                    java.util.regex.Matcher m = apk.matcher(as.getJSONObject(k).optString("name"));
                    if (!m.matches()) continue;
                    String v = m.group(1);
                    boolean pre = r.optBoolean("prerelease");
                    if (pre) { if (beta == null || newer(v, beta)) beta = v; if (v.equals(mine)) mineBeta = true; }
                    else if (stable == null || newer(v, stable)) stable = v;
                }
            }
            String best = stable;
            if (mineBeta && beta != null && (best == null || newer(beta, best))) best = beta;   // (con una beta, también las betas)
            if (best == null || !newer(best, mine)) return;
            if (best.equals(prefs().getString("updateSeen", ""))) return;
            final String v = best;
            OsLog.i("Hay una versión nueva de la app: " + v + " (esta es la " + mine + ")");
            ui.post(new Runnable() {
                @Override public void run() {
                    if (inGameNow || panels.containsKey(DIALOG_ID)) { ui.postDelayed(this, 30000); return; }   // (jugando o con otra pregunta: después)
                    showAlert(3, I18n.t("Hay una versión nueva de VRmin"),
                            String.format(I18n.host("La %s ya está. Para instalarla, conectá el visor a la Mac con el cable y tocá «Actualizar» en VRmin Host."), v),
                            I18n.t("Más tarde"), I18n.t("Entendido"), () -> prefs().edit().putString("updateSeen", v).apply());
                }
            });
        } catch (Exception e) { OsLog.i("No se pudo ver si hay una versión nueva: " + e.getMessage()); }
    }
    /// ¿a es más nueva que b? («1.31» > «1.28», «1.4» < «1.28»)
    private static boolean newer(String a, String b) {
        String[] x = a.split("\\."), y = b.split("\\.");
        for (int i = 0; i < Math.max(x.length, y.length); i++) {
            int p = 0, q = 0;
            try { p = i < x.length ? Integer.parseInt(x[i]) : 0; q = i < y.length ? Integer.parseInt(y[i]) : 0; } catch (NumberFormatException ignored) { }
            if (p != q) return p > q;
        }
        return false;
    }

    // ------------------------------------------------------------------ cierres inesperados
    /// Lo que pasó si la app se cerró sola la última vez (se manda al registro de la Mac al conectar), y desde ahora
    /// se guarda la pila si vuelve a pasar (parte nativa y parte Java).
    private void crashReport() {
        java.io.File nf = new java.io.File(getFilesDir(), "crash_native.txt"), jf = new java.io.File(getFilesDir(), "crash_java.txt");
        StringBuilder sb = new StringBuilder();
        try {
            if (android.os.Build.VERSION.SDK_INT >= 30) {
                android.app.ActivityManager am = (android.app.ActivityManager) getSystemService(ACTIVITY_SERVICE);
                java.util.List<android.app.ApplicationExitInfo> l = am.getHistoricalProcessExitReasons(getPackageName(), 0, 1);
                long seen = prefs().getLong("lastExitTs", 0);
                if (!l.isEmpty() && l.get(0).getTimestamp() > seen) {
                    android.app.ApplicationExitInfo x = l.get(0);
                    prefs().edit().putLong("lastExitTs", x.getTimestamp()).apply();
                    int r = x.getReason();
                    if (r == android.app.ApplicationExitInfo.REASON_CRASH || r == android.app.ApplicationExitInfo.REASON_CRASH_NATIVE
                            || r == android.app.ApplicationExitInfo.REASON_ANR || r == android.app.ApplicationExitInfo.REASON_LOW_MEMORY
                            || r == android.app.ApplicationExitInfo.REASON_EXCESSIVE_RESOURCE_USAGE)
                        sb.append("motivo ").append(r).append(" · ").append(x.getDescription())
                          .append(" · memoria ").append(x.getPss() / 1024).append(" MB · hace ")
                          .append((System.currentTimeMillis() - x.getTimestamp()) / 60000).append(" min\n");
                }
            }
        } catch (Throwable e) { OsLog.fallo(e); }
        for (java.io.File f : new java.io.File[]{nf, jf}) {
            if (f.length() > 0) {
                try (java.io.BufferedReader br = new java.io.BufferedReader(new java.io.FileReader(f))) {
                    String s; int n = 0;
                    while ((s = br.readLine()) != null && n++ < 45) sb.append(s).append('\n');
                } catch (Exception e) { OsLog.fallo(e); }
            }
            f.delete();
        }
        if (sb.length() > 0) nativeSetCrashNote(sb.toString());
        nativeSetCrashFile(nf.getAbsolutePath());
        final Thread.UncaughtExceptionHandler prev = Thread.getDefaultUncaughtExceptionHandler();
        Thread.setDefaultUncaughtExceptionHandler((t, e) -> {
            try (java.io.PrintWriter w = new java.io.PrintWriter(new java.io.FileWriter(jf))) {
                w.println("Java, hilo " + t.getName() + ":");
                e.printStackTrace(w);
            } catch (Throwable x) { OsLog.fallo(x); }
            if (prev != null) prev.uncaughtException(t, e);
        });
    }

    // ------------------------------------------------------------------ teclado
    private static final int KEYBOARD_ID = 0x2FFFFFC0;
    private boolean lastTyping = false, kbAutoOpened = false, inGameNow = false;
    // Pantalla de carga mientras se abre un juego (y un momento al cerrarse)
    private static final int LOADING_ID = 0x2FFFFFA0;
    private final Loading loading = new Loading(this, new Loading.Host() {
        @Override public void nativeLoading(boolean on) { nativeSetLoading(on); }
        @Override public void loadingBar(float x, float y, float w, float h) { nativeLoadingBar(x, y, w, h); }
        @Override public void loadingPanel(boolean on) {
            if (on) {
                if (panels.containsKey(LOADING_ID)) return;
                Panel p = createPanel(LOADING_ID, 620, 780, 1.25f, false);
                if (p == null) return;
                p.pres.getWindow().setBackgroundDrawable(new ColorDrawable(Color.TRANSPARENT));
                show(p, loading.build(p.pres.getContext()));   // (queda fija delante de donde mirabas al empezar)
            } else {
                Panel p = panels.remove(LOADING_ID);
                if (p == null) return;
                release(p);
                nativeDestroyPanel(LOADING_ID);
            }
        }
    });
    private String handGame = "";
    private long lastMacClick = 0, lastPanelOpen = 0;
    private int lastMacPanel = TV_ID;

    @Override public void setLocomotion() {
        android.content.SharedPreferences pr = prefs();
        nativeSetLocomotion(pr.getInt("turnMode", 0), pr.getInt("snapDeg", 30), pr.getInt("turnSpeed", 120),
                pr.getInt("moveMode", 0), pr.getFloat("moveSpeed", 2.0f), pr.getBoolean("vignette", true));
    }

    @Override public void toggleKeyboard() { toggleKeyboardFor(lastMacPanel); }
    private int lastTouched = 0;
    private void toggleKeyboardFor(int anchor) { if (panels.containsKey(KEYBOARD_ID)) closeKeyboard(); else { KeyboardUi.local = null; openKeyboard(anchor); kbAutoOpened = false; } }

    /// Abre el teclado debajo de esa pantalla o ventana (más chico que una ventana: unos 48 cm de ancho)
    /// Ángulo de las manos y el láser en los juegos, por mano
    private void applyHandAngles() {
        android.content.SharedPreferences pr = prefs();
        // (0.65 guardaba 85° / −130° / +80° al calibrar; ahora eso es el «0» de las manos: no sumarlo dos veces)
        if (!pr.getBoolean("handBase2", false)) {
            android.content.SharedPreferences.Editor ed = pr.edit().putBoolean("handBase2", true);
            if (pr.getInt("handPitchOffL", 0) == -85 && pr.getInt("handRollOffL", 0) == -130) ed.remove("handPitchOffL").remove("handRollOffL");
            if (pr.getInt("handPitchOffR", 0) == -85 && pr.getInt("handRollOffR", 0) == 80) ed.remove("handPitchOffR").remove("handRollOffR");
            ed.apply();
        }
        nativeSetHandAngles(pr.getInt(GameMenuUi.handKey("handPitchOffL"), 0), pr.getInt(GameMenuUi.handKey("handRollOffL"), 0),
                pr.getInt(GameMenuUi.handKey("handPitchOffR"), 0), pr.getInt(GameMenuUi.handKey("handRollOffR"), 0));   // (las de este juego)
        // Calibración de las manos (con los controles): por mano, de la palma al agarre y al rayo del control.
        // (la de antes, con las palmas hacia el visor, no se usa más)
        float[] q = new float[0];
        String[] c = pr.getString("handCal2", "").split(",");
        if (c.length == 30) try { q = new float[30]; for (int i = 0; i < 30; i++) q[i] = Float.parseFloat(c[i]); } catch (NumberFormatException e) { q = new float[0]; }
        nativeSetHandCal(q);
    }

    /// Calibrar las manos: mide 1,5 s y avisa qué manos quedaron (bit 0 izquierda, bit 1 derecha; 0 = ninguna)
    private void handCalibrate(java.util.function.IntConsumer done) {
        nativeHandCalibrate();
        final long t0 = android.os.SystemClock.uptimeMillis();
        final android.os.Handler h = new android.os.Handler(android.os.Looper.getMainLooper());
        Runnable poll = new Runnable() { @Override public void run() {
            float[] r = nativeHandCalResult();
            if (r[0] < 0 && android.os.SystemClock.uptimeMillis() - t0 < 4000) { h.postDelayed(this, 200); return; }
            int st = Math.max(0, (int) r[0]);
            if (st != 0 && st != 8) {   // (las dos manos: la que no se recalibró queda como estaba)
                StringBuilder b = new StringBuilder();
                for (int i = 1; i < r.length; i++) { if (i > 1) b.append(','); b.append(r[i]); }
                prefs().edit().putString("handCal2", b.toString()).apply();
            }
            done.accept(st);
        } };
        h.postDelayed(poll, 2500);
    }

    private void openKeyboard(int anchor) {
        if (panels.containsKey(KEYBOARD_ID)) return;
        OsLog.i("Teclado abierto");
        nativeSetKeyboardAnchor(anchor);
        Panel p = createPanel(KEYBOARD_ID, 1180, 470, 0.48f, false);
        if (p == null) return;
        p.pres.getWindow().setBackgroundDrawable(new ColorDrawable(Color.TRANSPARENT));
        if (inGameNow) { p.inGame = true; nativeSetPanelInGame(KEYBOARD_ID, true); }
        KeyboardUi k = new KeyboardUi(p.pres.getContext(), this::closeKeyboard);
        show(p, k.view());
    }

    @Override public void closeKeyboard() {
        kbAutoOpened = false;
        KeyboardUi.local = null;
        Panel p = panels.remove(KEYBOARD_ID);
        if (p == null) return;
        release(p);
        nativeDestroyPanel(KEYBOARD_ID);
    }

    // ------------------------------------------------------------------ juego VR
    private static final int GAME_MENU_ID = 0x2FFFFFD0;
    private GameMenuUi gameMenu;
    private final java.util.Set<Integer> following = new java.util.HashSet<>();   // ventanas fijadas a la vista

    /** Empieza o termina un juego VR (llega en el hilo de dibujo). */
    void onGameState(boolean on) { runOnUiThread(() -> setGameState(on)); }
    /** Mantener el botón de menú izquierdo durante un juego: abrir o cerrar su menú. */
    void onGameMenu(boolean open) { runOnUiThread(() -> { if (open) openGameMenu(); else closeGameMenuPanel(false); }); }

    /// Durante el juego, las ventanas de la sala dejan de recibir imagen (la Mac deja de mandarla) y vuelven al salir
    /** Cuándo empezó el juego que se está viendo (para «Jugando hace…» en su menú); 0 sin juego. */
    static volatile long gameSince = 0;
    static boolean isGamingForSettings(){return gameSince!=0;}

    private void setGameState(boolean on) {
        if (on != inGameNow) gameSince = on ? SystemClock.uptimeMillis() : 0;
        if(on!=inGameNow) {
            if(musicApp!=null) musicApp.active(!on && activityResumed);
            if(browser!=null) browser.active(!on && activityResumed);
            if(on) {
                ui.removeCallbacks(compactPoll);
            } else {
                if(panels.containsKey(PLAYER_ID) && !ui.hasCallbacks(compactPoll)) ui.postDelayed(compactPoll,3000);
                if(Link.I.isConnected()) DeskUi.sendCfg(this);
            }
        }
        if(!on) { if(companionOpen) closeWristMenu(); wristPin=-1; }
        inGameNow = on;
        setHud(prefs().getBoolean("hud", false));   // (el indicador es de los juegos: aparece al entrar y se va al salir)
        if(on) { lastTyping=false; lastMacClick=0; if(kbAutoOpened) closeKeyboard(); }
        syncPerformance();
        if(!on && !VRtice.writing()) VRtice.control(3);
        if(!on) closeScanNote();
        syncWidgets();
        loading.onGameState(on);
        for (Panel p : new java.util.ArrayList<>(panels.values())) {
            if (!on && p.root != null) p.root.invalidate();
            if (p.win == null) continue;
            if (!on && p.inGame) {
                if (p.gameOnly) { closeWindow(p.win.id); continue; }
                p.inGame = false;
                p.win.overlay(false);
                nativeSetPanelInGame(p.win.id, false);
            }
            if (p.inGame) continue;
            if (on && !p.paused) { p.win.pauseForGame(); p.paused = true; }
            else if (!on && p.paused) { p.win.start(); p.paused = false; }
        }
        if (!on) closeGameMenuPanel(false);
    }

    // ---- VRtice: el cartel de la guía (una capa aparte: nunca sale en la captura) y sus sonidos
    private static final int VRTICE_NOTE_ID = 0x2FFFFFD1;
    private Panel scanNote;
    private TextView scanText;
    private int scanDone, scanWait, scanPlace;
    private final Runnable noteGone = this::closeScanNote;
    private final Runnable scanTick = new Runnable() {
        @Override public void run() {
            if (scanNote == null) return;
            int g = VRtice.guide();
            boolean en = I18n.english();
            int done = g >> 1 & 127, total = g >> 8 & 127, wait = g >> 15 & 63;
            if (g < 0 || (g & 1) == 0) {   // (terminó, o se pausó)
                int state = g < 0 ? 0 : VRtice.control(0);
                if (state == -2) { ui.postDelayed(this, 120); return; }   // (todavía arma la última)
                int why = Math.max(0, state) / 1000000;
                if (g < 0 || why == 0) { closeScanNote(); return; }
                boolean all = total > 0 && done >= total;
                scanText.setText(all ? (en ? "Done! Hold the menu button to review and save." : "¡Listo! Mantené el botón de menú para revisar y guardar.")
                        : why == 6 ? (en ? "The game moved: the new photos would not match. Hold the menu button." : "El juego se movió: las fotos nuevas no encajarían. Mantené el botón de menú.")
                        : why == 7 ? (en ? "Not enough space on the headset (700 MB needed)." : "Falta espacio en el visor (hacen falta 700 MB).")
                        : why == 3 ? (en ? "Paused: the VR video is needed. Hold the menu button." : "En pausa: hace falta el video de RV. Mantené el botón de menú.")
                        : (en ? "Paused. Hold the menu button to continue." : "En pausa. Mantené el botón de menú para seguir."));
                scanSound(all ? 1.5f : .6f, all ? 3 : 1);
                ui.postDelayed(noteGone, 6000);
                return;
            }
            if (wait > 0) {
                if (wait != scanWait) scanSound(.8f, 1);
                scanText.setText((en ? "Starting in " : "Empieza en ") + wait + (en ? "\nLook straight ahead and hide the game's HUD." : "\nMirá al frente y ocultá los indicadores del juego."));
            } else {
                if (scanWait > 0) scanSound(1.2f, 1);
                if (done != scanDone) scanSound(1f + .5f * done / Math.max(1, total), 1);
                int p = VRtice.place(), at = p & 7, go = p >> 3 & 7, cm = p >> 6;
                String where = en ? new String[]{"Center", "From the right", "From the left", "From the front"}[at] : new String[]{"Centro", "Desde la derecha", "Desde la izquierda", "Desde adelante"}[at];
                if (at != scanPlace) { scanPlace = at; scanSound(1.4f, 2); }
                if (go > 0) scanText.setText((en ? "Move your head " + cm + " cm " + new String[]{"to the right", "to the left", "forward", "back", "up", "down"}[go - 1]
                        : "Corré la cabeza " + cm + " cm " + new String[]{"a la derecha", "a la izquierda", "hacia adelante", "hacia atrás", "hacia arriba", "hacia abajo"}[go - 1])
                        + "\n" + (at + 1) + (en ? " of 4  ·  Lean or take a small step; do not use the sticks" : " de 4  ·  Inclinate o dá un pasito; no uses los sticks"));
                else scanText.setText((done == 0 ? (en ? "Aim the ring at a dot and hold still" : "Llevá el aro a un punto y quedate quieto")
                        : (g >> 21 & 1) == 1 ? (en ? "Hold still…" : "Quieto…") : (en ? "Next dot: follow the arrow" : "El próximo punto: seguí la flecha"))
                        + "\n" + (at + 1) + (en ? " of 4 · " : " de 4 · ") + where + "  ·  " + done + " / " + total);
            }
            scanDone = done; scanWait = wait;
            ui.postDelayed(this, 120);
        }
    };
    private void scanSound(float pitch, int times) {
        for (int i = 0; i < times; i++) {
            float p = pitch * (1 + .25f * i);
            ui.postDelayed(() -> { if (clicks != null && clickId != 0) clicks.play(clickId, 1f, 1f, 1, 0, Math.min(2f, p)); }, i * 130L);
        }
    }
    private void openScanNote() {
        if (!openGameNote()) return;
        int g = VRtice.guide();
        scanDone = g < 0 ? 0 : g >> 1 & 127; scanWait = 0; scanPlace = VRtice.place() & 7;
        ui.post(scanTick);
    }
    // A la Mac no le queda memoria: se traba todo, y el aviso de su ventana no se ve con el visor puesto. Una vez por juego
    private int memoryLow;
    private boolean memoryTold;
    private void checkMacMemory() {
        if (!inGameNow) { memoryLow = 0; memoryTold = false; return; }
        org.json.JSONObject st = Link.I.state(), pf = st == null ? null : st.optJSONObject("perf");
        memoryLow = pf != null && pf.optInt("memoria") >= 2 ? memoryLow + 1 : 0;
        if (memoryLow < 7 || memoryTold || scanNote != null || !openGameNote()) return;   // (unos 15 segundos seguidos)
        memoryTold = true;
        String close = pf.optString("cerrar");
        scanText.setText(I18n.host("A la Mac no le queda memoria: el juego se puede trabar.") + "\n"
                + (close.isEmpty() ? I18n.host("Cerrá lo que no uses en la Mac.") : I18n.t("Lo que más usa: ") + close));
        ui.postDelayed(noteGone, 12000);
    }
    private boolean openGameNote() {
        closeScanNote();
        scanNote = createPanel(VRTICE_NOTE_ID, 640, 110, 0.52f, false);
        if (scanNote == null) return false;
        scanNote.inGame = true;
        nativeSetHud(VRTICE_NOTE_ID);
        Context c = scanNote.pres.getContext();
        android.widget.FrameLayout root = new android.widget.FrameLayout(c);
        scanText = Ui.label(c, "", 19, Ui.TEXT, true);
        scanText.setGravity(android.view.Gravity.CENTER);
        scanText.setPadding(Ui.dp(c, 20), Ui.dp(c, 10), Ui.dp(c, 20), Ui.dp(c, 10));
        scanText.setBackground(Ui.glass(c, 26, 215));
        root.addView(scanText, new android.widget.FrameLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT, android.view.Gravity.CENTER));
        scanNote.pres.getWindow().setBackgroundDrawable(new ColorDrawable(Color.TRANSPARENT));
        show(scanNote, root);
        return true;
    }
    private void closeScanNote() {
        ui.removeCallbacks(scanTick);
        ui.removeCallbacks(noteGone);   // (el cartel siguiente no se cierra con el reloj de este)
        if (scanNote == null) return;
        panels.remove(VRTICE_NOTE_ID);
        release(scanNote);
        nativeDestroyPanel(VRTICE_NOTE_ID);
        scanNote = null; scanText = null;
    }

    // ---- El guion para grabar (Guion): una tarjeta abajo de la vista que no sale en la grabación
    private static final int GUION_ID = 0x2FFFFFD2;
    private Panel guionPanel;
    private Guion guion;
    private java.io.File guionFile() { return new java.io.File(getExternalFilesDir(null), "guion.txt"); }
    private void setGuion(boolean on) {
        if (on == (guionPanel != null)) return;
        if (!on) {
            OsLog.oyente = null;
            panels.remove(GUION_ID);
            release(guionPanel);
            nativeDestroyPanel(GUION_ID);
            guionPanel = null; guion = null;
            return;
        }
        if (!nativeXrExtensions().contains("XR_FB_composition_layer_secure_content")) { showAlert(3, I18n.t("Guion para grabar"), I18n.t("Este visor no puede ocultar el guion en la grabación"), I18n.t("Cancelar"), I18n.t("Aceptar"), () -> {}); return; }
        try { guion = new Guion(new String(java.nio.file.Files.readAllBytes(guionFile().toPath()), java.nio.charset.StandardCharsets.UTF_8)); }
        catch (java.io.IOException e) { OsLog.fallo(e); return; }
        if (guion.vacio()) return;
        guionPanel = createPanel(GUION_ID, 760, 300, 0.66f, false);
        if (guionPanel == null) return;
        nativeSetHud(GUION_ID);
        show(guionPanel, guion.vista(guionPanel.pres.getContext()));
        OsLog.oyente = m -> ui.post(() -> { if (guion != null && guion.paso(m)) guion.mover(1); });
    }
    /** Un clic de joystick con el guion a la vista: 1 sigue, -1 vuelve. */
    void onGuion(int d) { ui.post(() -> { if (guion != null) guion.mover(d); }); }

    private void openGameMenu() {
        VRtice.control(2);
        closeScanNote();
        if (panels.containsKey(GAME_MENU_ID)) return;
        OsLog.i("Menú del juego abierto");
        Panel p = createPanel(GAME_MENU_ID, 1300, 820, 0.95f, false);
        if (p == null) { nativeCloseGameMenu(); return; }
        p.inGame = true;
        nativeSetPanelInGame(GAME_MENU_ID, true);
        p.pres.getWindow().setBackgroundDrawable(new ColorDrawable(Color.TRANSPARENT));
        gameMenu = new GameMenuUi(p.pres.getContext(), new GameMenuUi.Host() {
            @Override public void closeGameMenu() { closeGameMenuPanel(true); }
            @Override public void scanStarted() { closeGameMenuPanel(true); openScanNote(); }
            @Override public void recenterGame() { nativeGameRecenter(); }
            @Override public int wristPin() { return wristPin; }
            @Override public void pinWrist(int id,String app,String title,int w,int h) {
                wristPin=wristPin==id?-1:id;
                wristApp=app; wristTitle=title; wristW=w; wristH=h;
                if(wristPin>=0) liveChange("gameCompanion",true);
                closeGameMenuPanel(true);
            }
            @Override public void openGameWindow(int id, String app, String title, int w, int h) { VrActivity.this.openGameWindow(id, app, title, w, h); }
            @Override public boolean isWindowOpen(int id) { Panel q = panels.get(id); return q != null && q.inGame; }
            @Override public void setHud(boolean on) { VrActivity.this.setHud(on); }
            @Override public void live(String key,boolean on) { liveChange(key,on); }
            @Override public void setGameHands(boolean on) { nativeSetGameHands(on); }
            @Override public void setHandGestures(boolean on) { nativeSetHandGestures(on); }
            @Override public void setHandAngles(float pitch, float roll) { applyHandAngles(); }
            @Override public void setVigia(boolean on) { VrActivity.setVigia(on); if (on) closeGameMenuPanel(true); }
            @Override public boolean vigia() { return vigiaOn; }
            @Override public void vigiaCalibrate() { nativeVigiaCalibrate(); closeGameMenuPanel(true); }
            @Override public void applyHeight() { VrActivity.this.setHeight(MenuUi.effectiveHeight(prefs())); }
            @Override public void applyGestures() { VrActivity.this.applyGestures(); }
            @Override public void handCalibrate(java.util.function.IntConsumer done) { VrActivity.this.handCalibrate(done); }
            @Override public void resetHandCal() { prefs().edit().remove("handCal").remove("handCal2").apply(); applyHandAngles(); }
        });
        show(p, gameMenu.view());
        gameMenu.start();
    }

    private void closeGameMenuPanel(boolean tellNative) {
        if(companionOpen) closeWristMenu();
        Panel p = panels.remove(GAME_MENU_ID);
        if (gameMenu != null) { gameMenu.stop(); gameMenu = null; }
        if (p != null) { release(p); nativeDestroyPanel(GAME_MENU_ID); }
        if (tellNative) nativeCloseGameMenu();
    }

    /// Ventana o monitor de la Mac abierto desde el menú del juego: flota delante tuyo durante el juego
    private void openGameWindow(int id, String app, String title, int w, int h) {
        Panel p = panels.get(id);
        if (!inGameNow) return;
        if(wristPin==id) wristPin=-1;
        boolean temporary = p == null;
        if (temporary) { openWindow(id, app, title, w, h); p = panels.get(id); }
        if (p == null || p.win == null) return;
        if (temporary) p.gameOnly = true;
        if (!p.inGame) p.win.overlay(true);
        if (p.paused && p.win != null) { p.win.start(); p.paused = false; }
        p.inGame = true;
        nativeSetPanelInGame(id, true);
        if (p.root != null) p.root.invalidate();
        // Keep controller capture until the next long Menu press.
        closeGameMenuPanel(false);
        if (scanNote==null && openGameNote()) {
            scanText.setText(I18n.english()?"Hold Menu to resume play":"Mantené Menú para volver a jugar");
            ui.postDelayed(noteGone,3000);
        }
    }

    /// Cámaras del visor: para ver tus manos reales con el borde difuminado (sin permiso, se usa el passthrough de Meta)
    private static final String HEADSET_CAMERA = "horizonos.permission.HEADSET_CAMERA";
    private static final int CAMERA_REQUEST = 41;

    /// Quest Pro: seguir tus ojos (el foveated rendering va donde mirás). Solo se pide en visores que lo tienen
    private static final String EYE_TRACKING = "com.oculus.permission.EYE_TRACKING";
    private static final String USE_SCENE = "com.oculus.permission.USE_SCENE";

    private void askCamera() {
        try {
            java.util.List<String> ask = new java.util.ArrayList<>();
            if (checkSelfPermission(HEADSET_CAMERA) == android.content.pm.PackageManager.PERMISSION_GRANTED) nativeSetCameraAllowed(true);
            else ask.add(HEADSET_CAMERA);
            if (getPackageManager().hasSystemFeature("oculus.software.eye_tracking")) {
                if (checkSelfPermission(EYE_TRACKING) == android.content.pm.PackageManager.PERMISSION_GRANTED) nativeSetEyeAllowed(true);
                else ask.add(EYE_TRACKING);
            }
            // (VRmin OS: los datos espaciales: para que el visor encuentre tu teclado real)
            if (checkSelfPermission(USE_SCENE) != android.content.pm.PackageManager.PERMISSION_GRANTED) ask.add(USE_SCENE);
            if (!ask.isEmpty()) requestPermissions(ask.toArray(new String[0]), CAMERA_REQUEST);
        } catch (Exception e) {
            nativeSetCameraAllowed(false);
        }
    }

    /// Micrófono del visor (lo pide la parte nativa cuando la Mac quiere tu voz para un juego)
    private static final int MIC_REQUEST = 42;
    private boolean micPermissionChecked;
    @SuppressWarnings("unused")   // (desde la parte nativa)
    public void askMic() {
        runOnUiThread(() -> {
            micPermissionChecked = true;
            try {
                if (checkSelfPermission(android.Manifest.permission.RECORD_AUDIO) == android.content.pm.PackageManager.PERMISSION_GRANTED) nativeSetMicAllowed(true);
                else requestPermissions(new String[] { android.Manifest.permission.RECORD_AUDIO }, MIC_REQUEST);
            } catch (Exception e) {
                nativeSetMicAllowed(false);
            }
        });
    }

    @Override
    public void onRequestPermissionsResult(int code, String[] perms, int[] results) {
        super.onRequestPermissionsResult(code, perms, results);
        boolean ok = results.length > 0 && results[0] == android.content.pm.PackageManager.PERMISSION_GRANTED;
        if (code == PHOTOS_REQUEST) { java.util.function.Consumer<Boolean> k = photosAsk; photosAsk = null; if (k != null) k.accept(ok); return; }
        if (code == MIC_REQUEST) { nativeSetMicAllowed(ok); return; }
        if (code != CAMERA_REQUEST) return;
        for (int i = 0; i < perms.length && i < results.length; i++) {
            boolean yes = results[i] == android.content.pm.PackageManager.PERMISSION_GRANTED;
            if (HEADSET_CAMERA.equals(perms[i])) nativeSetCameraAllowed(yes);
            else if (EYE_TRACKING.equals(perms[i])) nativeSetEyeAllowed(yes);
        }
    }

    @Override
    protected void onDestroy() {
        OsLog.oyente = null;
        ui.removeCallbacks(perfTick);
        nativeMacTiming(false);
        ui.removeCallbacks(notifGone);
        ui.removeCallbacks(noticeFailed);
        Link.notif=null;
        ui.removeCallbacks(powerSample);
        ui.removeCallbacks(currentTick);
        if (watchingBattery) unregisterReceiver(batteryEvents);
        if (thermalService != null) {
            try { thermalService.removeThermalStatusListener(thermalEvents); } catch (RuntimeException ignored) {}
        }
        Widgets.stopAll();
        ui.removeCallbacks(solarClock);
        ui.removeCallbacks(hudTick);
        hud=null; hudText=null;
        for (Panel p : panels.values()) release(p);
        panels.clear();
        ui.removeCallbacks(compactPoll);
        if(browser!=null) { BrowserApp br=browser; browser=null; br.onMedia(()->{});br.destroy(); }
        Link.macMusicChanged=null;
        if(photos!=null) photos.destroy();
        if(musicApp!=null) musicApp.dispose();
        if(filesApp!=null) filesApp.dispose();
        if(settingsApp!=null) settingsApp.dispose();
        if(notesApp!=null) notesApp.dispose();
        super.onDestroy();
    }

    private Panel createPanel(int id, int dpW, int dpH, float meters, boolean tv) {
        boolean reading = id == COACH_ID || id == TIP_ID || id == NOTIF_ID || id == DIALOG_ID || id == GUION_ID;
        // Las ventanas separadas reciben video 1:1. Evitar componer casi el triple de píxeles sin detalle extra.
        boolean detached = (id & 0x78000000) == 0x48000000;
        float density = reading ? 2.25f : detached ? 1.25f : DENSITY;
        if (reading) meters *= 1.16f;
        // La TV recibe las dimensiones del video en píxeles. Pasar por dp puede perder una fila.
        int w = tv ? dpW : Math.round(dpW * density), h = tv ? dpH : Math.round(dpH * density);
        Surface s = nativeCreatePanel(id, w, h, meters, tv);
        if (s == null) return null;
        if (id != KEYBOARD_ID && id != GAME_MENU_ID) lastPanelOpen = SystemClock.uptimeMillis();
        DisplayManager dm = (DisplayManager) getSystemService(Context.DISPLAY_SERVICE);
        Panel p = new Panel();
        p.w = w; p.h = h;
        p.vd = dm.createVirtualDisplay("vrmin-" + id, w, h, Math.round(160 * density), s, DisplayManager.VIRTUAL_DISPLAY_FLAG_OWN_CONTENT_ONLY);
        p.pres = new Presentation(this, p.vd.getDisplay());
        p.pres.getWindow().setBackgroundDrawable(new ColorDrawable(Color.TRANSPARENT));   // (VRmin OS: siempre se ve el cuarto alrededor)
        panels.put(id, p);
        return p;
    }

    private static void detachTheme(Panel p) {
        if(p.root!=null && p.themeListener!=null) {
            android.view.ViewTreeObserver tree=p.root.getViewTreeObserver();
            if(tree.isAlive()) tree.removeOnGlobalLayoutListener(p.themeListener);
        }
        p.themeListener=null;
    }

    private void show(Panel p, View v) {
        detachTheme(p);
        p.root = v;
        p.pres.setContentView(v);
        p.pres.show();
        Theme.apply(v);
        // (lo que se agrega después, como una lista nueva, también toma el modo claro)
        p.themeListener=() -> { if(WidgetKit.light && p.root==v) Theme.apply(v); };
        v.getViewTreeObserver().addOnGlobalLayoutListener(p.themeListener);
    }

    /// VRmin OS: la forma del monitor virtual, igual que la de la pantalla principal: normal tiene la forma de la pantalla
    /// de la Mac; ancha, 21:9; ultra ancha, 32:9 (la Mac le pone la misma resolución que a la principal)
    private double monitorAspect(double a) {
        if (a > 0) return a;
        org.json.JSONObject st = Link.I.state(), md = st == null ? null : st.optJSONObject("mainDisplay");
        double w = md == null ? 0 : md.optDouble("w", 0), h = md == null ? 0 : md.optDouble("h", 0);
        return w > 0 && h > 0 ? w / h : 1.6;
    }
    /// El tamaño de la ventana del monitor con esa forma (hasta 2600 de ancho, sin cambiar la forma: antes la ultra ancha
    /// quedaba recortada a 2600 × 1000 y no tenía la forma de su imagen)
    private int[] monitorWindowSize(double a) {
        double asp = monitorAspect(a);
        int h = 1000, w = (int) Math.round(h * asp);
        if (w > 2600) { w = 2600; h = (int) Math.round(2600 / asp); }
        return new int[]{w, h};
    }

    /// VRmin OS: las esquinas redondas y el borde finito de vidrio de la pantalla de la Mac, en cualquier ventana con
    /// imagen (las de la Mac, el monitor virtual y las pantallas que se agreguen)
    private void roundCorners(int id, View v) {
        final float r = 22 * v.getResources().getDisplayMetrics().density;
        v.setOutlineProvider(new android.view.ViewOutlineProvider() {
            @Override public void getOutline(View w, android.graphics.Outline o) { o.setRoundRect(0, 0, w.getWidth(), w.getHeight(), r); }
        });
        v.setClipToOutline(true);
        // (lo de afuera de las esquinas queda transparente: si no, se veía el fondo negro en punta)
        if (v.getParent() instanceof View) ((View) v.getParent()).setBackgroundColor(android.graphics.Color.TRANSPARENT);
        // El borde de la pantalla principal ya lo compone OpenXR.
        if ((id & 0x78000000) == 0x48000000) {
            WidgetKit.Glass rim = new WidgetKit.Glass(DENSITY);
            rim.setColor(android.graphics.Color.TRANSPARENT);
            rim.setCornerRadius(r);
            v.setForeground(rim);
        }
        nativeSetCorner(id, r);
    }

    /// Cambió el modo claro u oscuro o la transparencia: todas las ventanas abiertas, en vivo
    private void restyleAll() {
        Theme.retint();
        if(browser!=null) browser.restyleStart();
        if(photos!=null) photos.restyle();
        for (Panel p : panels.values()) if (p.root != null) Theme.apply(p.root);
    }

    private void release(Panel p) {
        detachTheme(p);
        if (p.menu != null) p.menu.stop();
        if (p.desk != null) p.desk.stop();
        if (p.win != null) p.win.stop();
        try { p.pres.dismiss(); } catch (Exception ignored) { }
        p.vd.release();
    }

    // ------------------------------------------------------------------ llamadas desde la parte nativa
    /** Paquete de la Mac para la interfaz (estado, escritorio o ventana). Llega en el hilo de red. */
    void onUiPacket(byte[] data) { Link.I.handlePacket(data, data.length); }

    void onNativeConnection(boolean connected, String name) { Link.I.bridgeConnection(connected, name); runOnUiThread(() -> { refreshApps(); restoreTvNow(); if(connected && notesApp!=null) notesApp.reconnect(); }); }

    /** Primer mensaje para esa Mac (clave o código), o "" si hay que esperar el código. Llega en el hilo de red. */
    String authFor(String mac) { String a = Link.I.authJson(mac); return a == null ? "" : a; }

    /** La conexión con esa Mac ya está cifrada (o no: huella vacía): ¿es la de siempre? Llega en el hilo de red. */
    boolean trustMac(String mac, String huella) {
        if (Link.I.trust(mac, huella)) return true;
        OsLog.i("La identidad de " + mac + " no es la guardada: no se conecta");
        runOnUiThread(() -> {
            Link.I.disconnect();
            connectAt = 0;
            alertOwner=panels.containsKey(CONTROL_ID)?CONTROL_ID:MAC_ID;
            showAlert(3, I18n.host("No parece ser tu Mac"), I18n.host("Si reinstalaste VRmin Host o cambiaste de Mac, emparejala de nuevo. Si no, puede ser otra computadora de la red haciéndose pasar por ella."),
                    I18n.t("No conectar"), I18n.t("Emparejar de nuevo"), () -> { Link.I.forget(mac); appKey = ""; refreshMacUi(); });
            appKey = ""; refreshMacUi();
        });
        return false;
    }
    boolean knowsIdentity(String mac) { return Link.I.identity(mac) != null; }

    /** Miraste el reloj de la mano izquierda: abrir o cerrar el menú (igual que el botón del menú). Llega en el hilo de la VR. */
    // Guardar únicamente transiciones XR, sin títulos, imágenes ni datos de la Mac.
    private int traceCount;
    void onXrTrace(String line) {
        ui.post(() -> {
            if (!cleanStart || traceCount >= 80) return;
            java.io.File dir = getExternalFilesDir(null);
            if (dir == null) return;
            try (java.io.FileWriter out = new java.io.FileWriter(
                    new java.io.File(dir, "inicio-xr.txt"), traceCount > 0)) {
                out.write(SystemClock.elapsedRealtime() + " " + line + "\n");
                traceCount++;
            } catch (java.io.IOException e) { OsLog.fallo(e); }
        });
    }

    void onWatch() { runOnUiThread(() -> {
        if (!inGameNow) toggleHome();
    }); }   // (VRmin OS: el inicio, como la corona de visionOS)

    /// El menú del reloj: el mismo menú, en una pantallita que flota encima del reloj (otra forma de llegar a él)
    private static final int WRIST_ID = 0x2FFFFFE0;

    private int wristPin=-1, wristLive=-1, wristW, wristH;
    private String wristApp="", wristTitle="";
    private TextView wristSong, wristStats;
    private View wristPlay;
    private boolean companionOpen;
    private static native void nativeWristWindow(int id);

    void onGameWrist(boolean visible) {
        runOnUiThread(() -> {
            if(!visible) { if(companionOpen) closeWristMenu(); return; }
            if(inGameNow && gameMenu==null && prefs().getBoolean("gameCompanion",false)) openCompanion();
        });
    }

    // A pin belongs to the current game. Keep a desktop window's layout and
    // stop its video subscription whenever the wrist is lowered.
    private void showWristWindow() {
        if(wristPin<0) return;
        Panel p=panels.get(wristPin);
        if(p!=null && p.inGame) return;
        if(p==null) {
            openWindow(wristPin,wristApp,wristTitle,wristW,wristH,.27f);
            p=panels.get(wristPin);
            if(p==null) return;
            p.gameOnly=true;
        }
        if(p.win==null) return;
        wristLive=wristPin;
        nativeWristWindow(wristLive);
        p.inGame=true;
        p.win.overlay(true);
        if(p.paused) { p.win.start(); p.paused=false; }
        nativeSetPanelInGame(wristLive,true);
    }

    private void hideWristWindow() {
        int id=wristLive;
        if(id<0) return;
        wristLive=-1;
        Panel p=panels.get(id);
        if(p!=null && p.win!=null && p.inGame) {
            if(p.gameOnly) closeWindow(id);
            else {
                p.win.overlay(false);
                if(inGameNow) { p.win.pauseForGame(); p.paused=true; }
                p.inGame=false;
                nativeSetPanelInGame(id,false);
            }
        }
        nativeWristWindow(-1);
    }

    private final Runnable wristUpdate = new Runnable() {
        public void run() {
            if(!companionOpen || !inGameNow) return;
            org.json.JSONObject state=Link.I.state(), music=Link.macMusic;
            org.json.JSONObject perf=state==null?null:state.optJSONObject("perf");
            int fps=perf==null?0:perf.optInt("fps");
            String clock=android.text.format.DateFormat.getTimeFormat(VrActivity.this).format(new java.util.Date());
            String stats=clock+(fps>0?"    ·    "+fps+" FPS":"")+(headsetLevel>=0?"    ·    "+headsetLevel+"%":"");
            if(!stats.contentEquals(wristStats.getText())) wristStats.setText(stats);
            String title=music==null?"":music.optString("title");
            String artist=music==null?"":music.optString("artist");
            String song=title.isEmpty()?(I18n.english()?"Mac audio":"Audio de la Mac"):title+(artist.isEmpty()?"":"  ·  "+artist);
            if(wristSong!=null && !song.contentEquals(wristSong.getText())) wristSong.setText(song);
            String icon=music!=null && "playing".equals(music.optString("state"))?"pause":"play";
            if(wristPlay!=null && !icon.equals(wristPlay.getTag())) {
                wristPlay.setTag(icon);
                wristPlay.setForeground(Icons.of(wristPlay.getContext(),icon,23,WidgetKit.ON_ACCENT));
            }
            ui.postDelayed(this,1000);
        }
    };

    private void openCompanion() {
        if(companionOpen) return;
        showWristWindow();
        boolean pinned=wristLive>=0;
        Panel p=createPanel(WRIST_ID,360,pinned?60:158,pinned?.23f:.235f,false);
        if(p==null) { hideWristWindow(); return; }
        companionOpen=true; p.inGame=true;
        nativeSetPanelInGame(WRIST_ID,true);
        Context c=p.pres.getContext();
        p.pres.getWindow().setBackgroundDrawable(new ColorDrawable(Color.TRANSPARENT));
        LinearLayout card=new LinearLayout(c);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setGravity(android.view.Gravity.CENTER);
        card.setBackground(Ui.glass(c,30,238));
        nativeSetCorner(WRIST_ID,30*DENSITY);
        wristStats=Ui.label(c,"",19,WidgetKit.text(),true);
        wristStats.setGravity(android.view.Gravity.CENTER);
        wristStats.setSingleLine();
        card.addView(wristStats,new LinearLayout.LayoutParams(-1,Ui.dp(c,35)));
        if(!pinned) {
            wristSong=Ui.label(c,"",16,WidgetKit.sub(),true);
            wristSong.setGravity(android.view.Gravity.CENTER);
            wristSong.setSingleLine(true); wristSong.setEllipsize(android.text.TextUtils.TruncateAt.END);
            card.addView(wristSong,new LinearLayout.LayoutParams(Ui.dp(c,310),Ui.dp(c,32)));
            LinearLayout row=new LinearLayout(c);
            row.setGravity(android.view.Gravity.CENTER);
            String[] icons={"prev","play","next"};
            String[] commands={"prev","playpause","next"};
            for(int i=0;i<3;i++){
                final int k=i;
                int size=i==1?54:46;
                View button=HomeUi.round(c,icons[i],size,i==1?WidgetKit.ACCENT:WidgetKit.track(),
                        i==1?WidgetKit.ON_ACCENT:WidgetKit.text(),false,v->{
                    org.json.JSONObject m=Link.macMusic;
                    macMusic(commands[k],m==null?"":m.optString("app"));
                });
                if(i==1) wristPlay=button;
                LinearLayout.LayoutParams lp=new LinearLayout.LayoutParams(Ui.dp(c,size),Ui.dp(c,size));
                lp.leftMargin=lp.rightMargin=Ui.dp(c,10); row.addView(button,lp);
            }
            card.addView(row,new LinearLayout.LayoutParams(-1,Ui.dp(c,66)));
            macMusic("status","");
        }
        show(p,card);
        ui.post(wristUpdate);
    }

    private boolean wristFree = false;   // el menú del reloj quedó suelto (como una ventana más)

    @Override public boolean isWristMenuFree() { return wristFree; }

    @Override public void setWristMenuFree(boolean free) {
        wristFree = free;
        nativeSetWristFollow(!free);
        Panel p = panels.get(WRIST_ID);
        if (p != null && p.menu != null) p.menu.refreshWristButton();
    }

    @Override public void closeWristMenu() {
        hideWristWindow(); wristPlay=null;
        companionOpen=false; ui.removeCallbacks(wristUpdate); wristSong=null; wristStats=null;
        Panel p = panels.remove(WRIST_ID);
        if (p == null) return;
        release(p);
        nativeDestroyPanel(WRIST_ID);
    }

    /// Hora del Quest para el reloj (diferencia con UTC en minutos, con horario de verano)
    private void sendTimeZone() {
        nativeSetTimeZone(java.util.TimeZone.getDefault().getOffset(System.currentTimeMillis()) / 60000);
    }

    private NotesApp notesApp;
    private boolean activityResumed;
    @Override protected void onResume() {
        super.onResume();
        activityResumed=true;
        if (micPermissionChecked) {
            nativeSetMicAllowed(checkSelfPermission(android.Manifest.permission.RECORD_AUDIO)
                    == android.content.pm.PackageManager.PERMISSION_GRANTED);
        }
        if(panels.containsKey(PLAYER_ID) && !ui.hasCallbacks(compactPoll)) ui.post(compactPoll);
        if(musicApp!=null) musicApp.active(!inGameNow);
        if(browser!=null) browser.active(!inGameNow);
        syncWidgets();
        sendTimeZone();
    }
    @Override protected void onPause() {
        nativeRememberStation(false);
        VRtice.control(2);
        energyHistory.interrupt();
        if(notesApp!=null) notesApp.flush();
        if(browser!=null) browser.active(false);
        activityResumed=false;
        ui.removeCallbacks(compactPoll);
        if(musicApp!=null) musicApp.active(false);
        syncWidgets();
        super.onPause();
    }

    /** Macs que se ven en la red (lo manda la parte nativa cada segundo). */
    void onMacs(String json) {
        java.util.List<Link.Mac> list = new java.util.ArrayList<>();
        try {
            org.json.JSONArray a = new org.json.JSONArray(json);
            for (int i = 0; i < a.length(); i++) {
                org.json.JSONObject o = a.getJSONObject(i);
                Link.Mac m = new Link.Mac(o.optString("name"), o.optString("ip"), 9100);
                m.idle = o.optBoolean("idle");
                m.usb = o.optBoolean("usb");
                list.add(m);
            }
        } catch (Exception e) { OsLog.fallo(e); }
        if (!list.isEmpty() && foundMac.compareAndSet(false, true))
            android.util.Log.i("VRmin", "Actividad → primera Mac: " + (SystemClock.elapsedRealtime() - activityStartMs) + " ms");
        Link.I.setBridgeMacs(list);
        // (VRmin OS, como en visionOS: al abrir VRmin no se conecta sola; mirás tu Mac y tocás «Connect» —o desde la app Mac—)
        runOnUiThread(this::refreshApps);
    }

    /** Puntero de un control sobre un panel: 0 mover, 1 apretar, 2 arrastrar, 3 soltar, 4 rueda, 5 salió, 6 deslizar a los costados. */
    private Panel draggingControl;
    // Walk the hit path, from the deepest scrollable menu outwards. Off-screen
    // Android presentations do not always dispatch wheel events to ScrollView.
    private boolean scrollMenu(View v,float x,float y,float wheel) {
        if(v.getVisibility()!=View.VISIBLE || x<0 || y<0 || x>=v.getWidth() || y>=v.getHeight()) return false;
        if(v instanceof ViewGroup && !(v instanceof android.webkit.WebView)) {
            ViewGroup group=(ViewGroup)v;
            for(int i=group.getChildCount()-1;i>=0;--i) {
                View child=group.getChildAt(i);
                if(scrollMenu(child,x+v.getScrollX()-child.getX(),y+v.getScrollY()-child.getY(),wheel))return true;
            }
        }
        int delta=Math.round(-wheel*Ui.dp(v.getContext(),44));
        if(delta==0 || !v.canScrollVertically(Integer.signum(delta))) return false;
        if(v instanceof android.widget.ScrollView) ((android.widget.ScrollView)v).smoothScrollBy(0,delta);
        else if(v instanceof android.widget.AbsListView) ((android.widget.AbsListView)v).scrollListBy(delta);
        else return false;
        return true;
    }

    void onPointer(int id, int action, float u, float v, float scroll) {
        ui.post(() -> {
            if (action == 6) { if (id == PHOTOS_ID && photos != null) photos.slide(scroll); return; }
            Panel p = panels.get(id);
            if (p == null || p.root == null) return;
            // Clic en una pantalla o ventana de la Mac: si enseguida aparece un lugar para escribir, el teclado se abre debajo de ella
            if (action == 1 && (p.win != null || id == TV_ID)) { lastMacClick = SystemClock.uptimeMillis(); lastMacPanel = id; }
            if (action == 1 && id != KEYBOARD_ID) lastTouched = id;   // (el teclado del visor aparece debajo de donde tocaste)
            float x = u * p.root.getWidth(), y = v * p.root.getHeight();
            if (p.cropW > 0) { x = (p.root.getWidth() - p.cropW) / 2f + u * p.cropW; y = (p.root.getHeight() - p.cropH) / 2f + v * p.cropH; }
            long now = SystemClock.uptimeMillis();
            if(id==CONTROL_ID && (action==1 || action==3)) draggingControl=action==1?p:null;
            lift(p, id, action, x, y);
            MotionEvent e;
            switch (action) {
                case 0:
                case 5:
                    e = MotionEvent.obtain(now, now, action == 0 ? MotionEvent.ACTION_HOVER_MOVE : MotionEvent.ACTION_HOVER_EXIT, x, y, 0);
                    e.setSource(InputDevice.SOURCE_MOUSE);
                    p.root.dispatchGenericMotionEvent(e);
                    break;
                case 1:
                    p.downTime = now;
                    e = MotionEvent.obtain(now, now, MotionEvent.ACTION_DOWN, x, y, 0);
                    e.setSource(InputDevice.SOURCE_TOUCHSCREEN);
                    p.root.dispatchTouchEvent(e);
                    break;
                case 2:
                case 3:
                    e = MotionEvent.obtain(p.downTime, now, action == 2 ? MotionEvent.ACTION_MOVE : MotionEvent.ACTION_UP, x, y, 0);
                    e.setSource(InputDevice.SOURCE_TOUCHSCREEN);
                    p.root.dispatchTouchEvent(e);
                    break;
                case 4: {
                    if(id!=TV_ID && p.win==null && scrollMenu(p.root,x,y,scroll)) return;
                    MotionEvent.PointerProperties[] pp = {new MotionEvent.PointerProperties()};
                    pp[0].id = 0; pp[0].toolType = MotionEvent.TOOL_TYPE_MOUSE;
                    MotionEvent.PointerCoords[] pc = {new MotionEvent.PointerCoords()};
                    pc[0].x = x; pc[0].y = y;
                    pc[0].setAxisValue(MotionEvent.AXIS_VSCROLL, scroll);
                    e = MotionEvent.obtain(now, now, MotionEvent.ACTION_SCROLL, 1, pp, pc, 0, 0, 1f, 1f, 0, 0, InputDevice.SOURCE_MOUSE, 0);
                    p.root.dispatchGenericMotionEvent(e);
                    break;
                }
                default: return;
            }
            e.recycle();
        });
    }

    // ------------------------------------------------------------------ Profundidad al apuntar y al apretar
    private boolean pointClickable;
    /** Al apretar algo, una onda (Ui.liftPress); el puntero crece sobre lo que se puede tocar. No en las pantallas de la Mac. */
    private void lift(Panel p, int id, int action, float x, float y) {
        boolean macScreen = p.win != null || id == TV_ID;
        View target = null;
        if (!macScreen && action != 5 && p.root instanceof ViewGroup) target = clickableAt((ViewGroup) p.root, x, y, p.root.getWidth(), p.root.getHeight());
        if (action == 2) target = p.lifted;   // (mientras se arrastra, sigue el mismo)
        if (action == 0 && target != null && target != p.lifted) nativeUiTick();   // un toquecito al pasar a otro botón
        p.lifted = target;
        if (target != null && action == 1) Ui.liftPress(target);
        boolean c = target != null;
        if (c != pointClickable) { pointClickable = c; nativeSetPointClickable(c); }
    }

    /** Lo más profundo que se puede tocar bajo (x, y); no los contenedores grandes (el panel entero, una lista). */
    private static View clickableAt(ViewGroup g, float x, float y, int rootW, int rootH) {
        View found = null;
        ViewGroup cur = g;
        float cx = x, cy = y;
        while (cur != null) {
            View hit = null;
            for (int i = cur.getChildCount() - 1; i >= 0; i--) {
                View ch = cur.getChildAt(i);
                if (ch.getVisibility() != View.VISIBLE || ch.getAlpha() < 0.05f) continue;
                float lx = cx - ch.getLeft() + cur.getScrollX(), ly = cy - ch.getTop() + cur.getScrollY();
                if (lx >= 0 && ly >= 0 && lx < ch.getWidth() && ly < ch.getHeight()) { hit = ch; cx = lx; cy = ly; break; }
            }
            if (hit == null) break;
            boolean small = hit.getWidth() < rootW * 0.6f || hit.getHeight() < rootH * 0.4f;
            if (hit.isClickable() && hit.isEnabled() && small && !(hit instanceof android.widget.AbsSeekBar) && !(hit instanceof android.widget.EditText)) found = hit;
            cur = hit instanceof ViewGroup ? (ViewGroup) hit : null;
        }
        return found;
    }

    // ------------------------------------------------------------------ MenuUi.Host
    /// Intensidad del 3D: 100% = correr la imagen 1,5% del ancho
    private static final float MAX_3D = 0.015f;
    private static final int HUD_ID = 0x2FFFFFF0;

    @Override public boolean inVR() { return true; }
    @Override public void enterVR() { }
    @Override public void exitVR() { nativeExitVR(); }
    /// «Cerrar VRmin» desde Studio: el panel (MainActivity) corre en otro proceso y quedaba abierto. Se cierran
    /// todas las tareas de la app y los otros procesos suyos, y después este.
    @Override public void quitApp() {
        try {
            android.app.ActivityManager am = (android.app.ActivityManager) getSystemService(ACTIVITY_SERVICE);
            for (android.app.ActivityManager.AppTask t : am.getAppTasks()) t.finishAndRemoveTask();
        } catch (Exception e) { OsLog.fallo(e); }
        finishAffinity();
        new android.os.Handler(android.os.Looper.getMainLooper()).postDelayed(() -> {
            try {
                android.app.ActivityManager am = (android.app.ActivityManager) getSystemService(ACTIVITY_SERVICE);
                int me = android.os.Process.myPid();
                for (android.app.ActivityManager.RunningAppProcessInfo p : am.getRunningAppProcesses())
                    if (p.pid != me && p.processName.startsWith(getPackageName())) android.os.Process.killProcess(p.pid);
            } catch (Exception e) { OsLog.fallo(e); }
            System.exit(0);
        }, 300);
    }
    @Override public void set3DMode(int mode) { nativeSet3DMode(mode); if (tv3dPaint != null) tv3dPaint.run(); }
    @Override public void set3DStrength(float s) { nativeSet3DStrength(s * MAX_3D); if (tv3dPaint != null) tv3dPaint.run(); }
    @Override public void setLeds(boolean on) { nativeSetLeds(on); }
    @Override public void setHandModel(int m) { nativeSetHandModel(m); }
    @Override public void setHandColor(int c) { nativeSetHandColor(c); }
    @Override public void setLaser(int color, float gain) { nativeSetLaser(color, gain); }
    @Override public void setWatch(boolean on) { nativeSetWatch(on); }
    @Override public void setRealHands(boolean on) { nativeSetRealHands(on); }
    @Override public void setHandTracking(boolean on) { nativeSetHandTracking(on); }
    /// Modo Centinela desde los modos de la barra lateral (en Studio)
    @Override public void enterSentinel() { setVigia(true); }
    @Override public void setHandColor(float sat) { nativeSetHandSat(sat); }
    @Override public void setEdgeSoft(float v) { nativeSetEdgeSoft(v); }
    @Override public void setPortal(boolean on) {
        nativeSetPortal(on);   // (el cartel de cómo dibujarlo lo muestra el menú, encima de sí mismo)
    }

    /// Cómo dibujar el portal: un cartelito delante tuyo que se va solo cuando el portal quedó listo
    private static final int PORTAL_HINT_ID = 0x2FFFFFB0;
    private void showPortalHint() {
        closePortalHint();
        Panel p = createPanel(PORTAL_HINT_ID, 760, 250, 0.55f, false);
        if (p == null) return;
        p.pres.getWindow().setBackgroundDrawable(new ColorDrawable(Color.TRANSPARENT));
        Context c = p.pres.getContext();
        android.widget.LinearLayout box = new android.widget.LinearLayout(c);
        box.setOrientation(android.widget.LinearLayout.VERTICAL);
        box.setGravity(android.view.Gravity.CENTER_VERTICAL);
        box.setBackground(Ui.glass(c, 32, 235));
        box.setPadding(Ui.dp(c, 26), Ui.dp(c, 20), Ui.dp(c, 26), Ui.dp(c, 20));
        TextView title = Ui.label(c, I18n.t("Dibujá el portal"), 22, Ui.TEXT, true);
        title.setAccessibilityHeading(true);
        Ui.leadingIcon(title,"portal",22,WidgetKit.accentInk());
        title.setCompoundDrawablePadding(Ui.dp(c, 8));
        box.addView(title);
        TextView body = Ui.label(c, I18n.t("Fuera de las ventanas, pellizcá con la mano del láser (o apretá el gatillo) y, sin soltar, recorré el contorno de lo que querés ver con la punta del índice o del control. Al soltar, el portal queda listo."), 16, Ui.TEXT2, false);
        body.setPadding(0, Ui.dp(c, 8), 0, 0);
        box.addView(body);
        box.setClickable(true);
        box.setOnClickListener(v -> closePortalHint());   // (tocarlo también lo cierra)
        show(p, box);
    }
    // VRmin OS: ⌘Z volvió atrás un «cerrar»: se abre de nuevo (la parte nativa la pone donde estaba). false si no se puede
    // (una ventana sacada de la Mac ya volvió a la Mac: esa no)
    private final java.util.Map<Integer, Object[]> closedRecipe = new java.util.HashMap<>();
    @SuppressWarnings("unused")   // (desde la parte nativa)
    boolean reopenForUndo(int id) {
        if (panels.containsKey(id)) return true;
        if (id == TV_ID) { if (!Link.I.isConnected()) return false; showMacScreen(); return true; }
        if (id == Widgets.GROUP_ID) { setWidgetsHidden(false); return true; }
        if (id >= GAMES_ID && id <= FILES_ID) { bringApp(id); return true; }
        Object[] r = closedRecipe.get(id);
        if (r == null || tornWins.contains(id) || (id & WindowUi.DISPLAY_BIT) != 0) return false;
        openWindow(id, (String) r[0], (String) r[1], (Integer) r[2], (Integer) r[3], (Float) r[4]);
        return true;
    }

    // VRmin OS, como en visionOS: un clic suave al tocar un botón, que suena desde donde está (izquierda o derecha, más
    // bajo si está lejos). El sonido se arma acá mismo (un «tic» de 30 ms: dos tonos que se apagan rápido) y se guarda una vez.
    private android.media.SoundPool clicks;
    private int clickId = 0;
    private void loadClick() {
        try {
            final int rate = 48000, n = rate * 30 / 1000;
            java.io.ByteArrayOutputStream pcm = new java.io.ByteArrayOutputStream();
            for (int i = 0; i < n; i++) {
                double t = (double) i / rate, env = Math.exp(-t / 0.0045) * Math.min(1, i / 24.0);
                double v = 0.55 * Math.sin(2 * Math.PI * 1850 * t) + 0.25 * Math.sin(2 * Math.PI * 3300 * t);
                int x = (int) Math.round(v * env * 0.5 * 32767);
                pcm.write(x & 0xFF); pcm.write((x >> 8) & 0xFF);
            }
            byte[] d = pcm.toByteArray();
            java.nio.ByteBuffer h = java.nio.ByteBuffer.allocate(44).order(java.nio.ByteOrder.LITTLE_ENDIAN);
            h.put("RIFF".getBytes()).putInt(36 + d.length).put("WAVEfmt ".getBytes()).putInt(16).putShort((short) 1).putShort((short) 1)
             .putInt(rate).putInt(rate * 2).putShort((short) 2).putShort((short) 16).put("data".getBytes()).putInt(d.length);
            java.io.File f = new java.io.File(getCacheDir(), "click.wav");
            try (java.io.FileOutputStream o = new java.io.FileOutputStream(f)) { o.write(h.array()); o.write(d); }
            clicks = new android.media.SoundPool.Builder().setMaxStreams(3).setAudioAttributes(new android.media.AudioAttributes.Builder()
                    .setUsage(android.media.AudioAttributes.USAGE_ASSISTANCE_SONIFICATION)
                    .setContentType(android.media.AudioAttributes.CONTENT_TYPE_SONIFICATION).build()).build();
            clickId = clicks.load(f.getPath(), 1);
        } catch (Exception e) { clicks = null; }
    }
    @SuppressWarnings("unused")   // (desde la parte nativa)
    public void onClickSound(float pan, float vol) {
        if (clicks == null || clickId == 0 || !prefs().getBoolean("clickSound", true)) return;
        double a = (pan + 1) * Math.PI / 4;   // (paneo de igual potencia)
        clicks.play(clickId, (float) (Math.cos(a) * vol), (float) (Math.sin(a) * vol), 0, 0, 1f);
    }

    // VRmin OS, como en visionOS: mirás tu Mac (la notebook que encuentra el detector) y arriba de su pantalla aparece un
    // botón para conectarte: si ya estás conectado, abre la pantalla de la Mac; si no, se conecta a la última y la abre
    private static final int MAC_BTN_ID = 0x2FFFFFB5;   // (0xB1 es el aviso de pausa y 0xB2 el menú de efectos)
    @SuppressWarnings("unused")   // (desde la parte nativa)
    public void onMacButton(boolean show) { runOnUiThread(() -> { if (show) showMacButton(); else closeMacButton(); }); }
    private void showMacButton() {
        if (panels.containsKey(MAC_BTN_ID) || macBtnDismissed) return;
        // (como en visionOS —visto en un video—: justo arriba de la pantalla, chiquito: un circulito con la cruz para
        //  descartarlo y, al lado, una cápsula de vidrio oscuro con el ícono de pantalla y «Connect»; aparece suave)
        Panel p = createPanel(MAC_BTN_ID, 330, 48, 0.15f, false);
        if (p == null) return;
        p.pres.getWindow().setBackgroundDrawable(new ColorDrawable(Color.TRANSPARENT));
        Context c = p.pres.getContext();
        android.widget.LinearLayout row = new android.widget.LinearLayout(c);
        row.setOrientation(android.widget.LinearLayout.HORIZONTAL);
        row.setGravity(android.view.Gravity.CENTER);
        row.setBackground(Ui.glass(c,24,235));
        row.setPadding(Ui.dp(c,4),0,Ui.dp(c,6),0);
        TextView x = new TextView(c);
        x.setContentDescription(I18n.t("Cerrar"));
        x.setText("×");
        x.setTextColor(Color.WHITE);
        x.setTextSize(android.util.TypedValue.COMPLEX_UNIT_SP, 18);
        x.setGravity(android.view.Gravity.CENTER);
        x.setIncludeFontPadding(false);
        x.setBackground(Ui.hoverable(c,Ui.FILL,20,false));
        x.setClickable(true);
        x.setOnClickListener(v -> { macBtnDismissed = true; closeMacButton(); });
        row.addView(x, new android.widget.LinearLayout.LayoutParams(Ui.dp(c, 40), Ui.dp(c, 40)));
        TextView b = Ui.label(c, I18n.t("Conectar"), 15, Color.WHITE, true);
        Ui.leadingIcon(b, "display", 16, Ui.ACCENT);
        b.setCompoundDrawablePadding(Ui.dp(c, 6));
        b.setGravity(android.view.Gravity.CENTER);
        b.setBackground(Ui.hoverable(c,Ui.ACCENT_SEL,20,false));
        b.setPadding(Ui.dp(c,10),0,Ui.dp(c,10),0);
        b.setSingleLine(true);
        b.setEllipsize(android.text.TextUtils.TruncateAt.END);
        b.setClickable(true);
        b.setOnClickListener(v -> macButtonClick());
        android.widget.LinearLayout.LayoutParams bl = new android.widget.LinearLayout.LayoutParams(0, Ui.dp(c, 40),1f);
        bl.leftMargin = Ui.dp(c, 6);
        row.addView(b, bl);
        TextView pin = Ui.label(c, "", 13, Color.WHITE, true);
        pin.setGravity(android.view.Gravity.CENTER);
        pin.setSingleLine(true);
        styleMacPin(pin, nativeMacPin(-1));
        pin.setOnClickListener(v -> {
            boolean want=!nativeMacPin(-1);
            boolean on=nativeMacPin(want?1:0);
            styleMacPin(pin,on);
            if(want && !on) pin.setText(I18n.english()?"Full":"Sin lugar");
        });
        android.widget.LinearLayout.LayoutParams pl = new android.widget.LinearLayout.LayoutParams(Ui.dp(c, 72), Ui.dp(c, 40));
        pl.leftMargin = Ui.dp(c, 6);
        row.addView(pin, pl);
        // Sin segundos ni consultas a la Mac. TextClock se detiene al retirar la vista.
        android.widget.TextClock clock = new android.widget.TextClock(c);
        clock.setFormat12Hour("h:mm");
        clock.setFormat24Hour("HH:mm");
        clock.setTextSize(android.util.TypedValue.COMPLEX_UNIT_SP, 13);
        clock.setTextColor(Color.WHITE);
        clock.setGravity(android.view.Gravity.CENTER);
        android.widget.LinearLayout.LayoutParams cl = new android.widget.LinearLayout.LayoutParams(Ui.dp(c, 56), Ui.dp(c, 40));
        cl.leftMargin = Ui.dp(c, 6);
        row.addView(clock, cl);
        row.setAlpha(0f);
        show(p, row);
        row.animate().alpha(1f).setStartDelay(150).setDuration(450).start();
    }
    private void styleMacPin(TextView pin, boolean pinned) {
        pin.setText(I18n.english() ? (pinned ? "Unpin" : "Pin") : (pinned ? "Soltar" : "Fijar"));
        pin.setTag("accentChoice");
        pin.setSelected(pinned);
        pin.setBackground(OsScreens.actionSurface(pin.getContext(),pinned));
        Theme.apply(pin);
    }
    private boolean macBtnDismissed = false;   // (la cruz: no vuelve hasta que reabras VRmin)
    private void closeMacButton() {
        Panel p = panels.remove(MAC_BTN_ID);
        if (p == null) return;
        release(p);
        nativeDestroyPanel(MAC_BTN_ID);
    }
    private void macButtonClick() {
        // El detector retira el acceso al aparecer el escritorio. Si falla, se puede reintentar.
        if (connectAt != 0 || pairMac != null || panels.containsKey(TV_ID)) return;
        if (Link.I.isConnected()) { nativeMacTiming(true); showMacScreen(); return; }
        String last = prefs().getString("lastMac", "");
        Link.Mac pick = null;
        for (Link.Mac m : Link.I.macs()) if (Link.I.isPaired(m.name) && (pick == null || m.name.equals(last))) pick = m;
        if (pick != null) {
            macTapTime = SystemClock.elapsedRealtime();
            nativeMacTiming(true);
            watchConnect(pick);
            Link.I.connectTo(pick);
        }
        else bringApp(MAC_ID);   // (ninguna emparejada a la vista: la lista de Macs)
    }

    private void closePortalHint() {
        Panel p = panels.remove(PORTAL_HINT_ID);
        if (p == null) return;
        release(p);
        nativeDestroyPanel(PORTAL_HINT_ID);
    }
    /// Controles y manos en pausa o activos de nuevo (lo cambia la parte nativa con A+B, X+Y, pulgar y meñique derecho
    /// o el botón de la barra): en pausa, un cartel donde aparece el teclado que queda hasta volver (así cualquiera sabe
    /// cómo); al volver, otro que se va solo
    private static final int LOCK_NOTE_ID = 0x2FFFFFB1;
    void onInputLock(boolean on) {
        runOnUiThread(() -> {
            Panel old = panels.remove(LOCK_NOTE_ID);
            if (old != null) { release(old); nativeDestroyPanel(LOCK_NOTE_ID); }
            nativeSetKeyboardAnchor(lastMacPanel);   // (debajo de la última pantalla que usaste)
            Panel p = createPanel(LOCK_NOTE_ID, 760, 220, 0.5f, false);
            if (p == null) return;
            p.pres.getWindow().setBackgroundDrawable(new ColorDrawable(Color.TRANSPARENT));
            Context c = p.pres.getContext();
            android.widget.LinearLayout box = new android.widget.LinearLayout(c);
            box.setOrientation(android.widget.LinearLayout.VERTICAL);
            box.setGravity(android.view.Gravity.CENTER_VERTICAL);
            box.setBackground(Ui.glass(c, 32, 235));
            box.setPadding(Ui.dp(c, 26), Ui.dp(c, 20), Ui.dp(c, 26), Ui.dp(c, 20));
            TextView title = Ui.label(c, I18n.t(on ? "Controles y manos en pausa" : "Controles y manos activos"), 22, Ui.TEXT, true);
            title.setAccessibilityHeading(true);
            Ui.leadingIcon(title, on ? "pause" : "hand", 22, WidgetKit.accentInk());
            title.setCompoundDrawablePadding(Ui.dp(c, 8));
            box.addView(title);
            TextView body = Ui.label(c, I18n.t(on ? "Nada toca las pantallas ni los menús. Para volver: mantené A y B (o X e Y) un segundo, o juntá el pulgar con el meñique derecho."
                                                   : "El láser y las manos vuelven a tocar las pantallas y los menús."), 16, Ui.TEXT2, false);
            body.setPadding(0, Ui.dp(c, 8), 0, 0);
            box.addView(body);
            show(p, box);
            if (!on) new android.os.Handler(android.os.Looper.getMainLooper()).postDelayed(() -> {
                Panel q = panels.get(LOCK_NOTE_ID);
                if (q == p) { panels.remove(LOCK_NOTE_ID); release(q); nativeDestroyPanel(LOCK_NOTE_ID); }
            }, 3000);
        });
    }

    /** El portal quedó listo (llega en el hilo de dibujo). */
    void onPortalDone() { runOnUiThread(() -> { OsLog.i("Portal abierto"); MenuUi.portalDone(); closePortalHint(); }); }   // (listo: el cartel se va)
    @Override public void setLaserNoTouch(boolean on) { nativeSetLaserNoTouch(on); }
    @Override public void setHandGestures(boolean on) { nativeSetHandGestures(on); }
    @Override public void setHeight(float m) { nativeSetHeight(m); nativeSetVigiaHeight(MenuUi.vigiaHeight(prefs())); }
    @Override public void setHandMove(boolean on) { nativeSetHandMove(on); }
    @Override public void setCableOnly(boolean on) { nativeSetCableOnly(on); }
    /// Gestos de las manos (sala VR y juegos, por mano) → parte nativa
    @Override public void applyGestures() {
        for (int p = 0; p < 2; p++) for (int h = 0; h < 2; h++) nativeSetGestureMap(p, h, GestureUi.load(prefs(), p, h));
    }
    @Override public void recenter() { nativeRecenter(); }
    @Override public void setFrameGen(int mode) { nativeSetFrameGen(mode); }
    @Override public void setLight(float g) { nativeSetLight(g); }
    @Override public void setImage(float b, float c, float s, float sharp, float warm) { nativeSetImage(b, c, s, sharp, warm); }
    private static final String[] LIVE_KEYS={"gameSgsr","displayLock","mixedHands","gameCompanion"};
    private final java.util.Map<String,Long> liveSent = new java.util.HashMap<>();
    private void applyLiveVR() {
        nativeSetSgsr(prefs().getBoolean("gameSgsr",false));
        nativeLiveVR(prefs().getBoolean("displayLock",true),prefs().getBoolean("mixedHands",false),prefs().getBoolean("gameCompanion",false));
    }
    private void liveChange(String key, boolean value) {
        prefs().edit().putBoolean(key,value).apply();
        applyLiveVR();
        if (Link.I.isConnected()) {
            liveSent.put(key,SystemClock.uptimeMillis());
            Link.I.send("{\"type\":\"liveVR\",\"msg\":\""+key+"\",\"on\":"+value+"}");
        }
    }
    private void syncLiveVR(org.json.JSONObject incoming) {
        if (incoming==null) return;
        boolean changed=false;
        for(String key:LIVE_KEYS) {
            boolean local=prefs().getBoolean(key,key.equals("displayLock"));
            Long sent=liveSent.get(key);
            if(!incoming.has(key)) {
                if(sent==null && prefs().contains(key)) liveChange(key,local);
                continue;
            }
            boolean remote=incoming.optBoolean(key);
            if(local==remote) { liveSent.remove(key); continue; }
            if(sent!=null && SystemClock.uptimeMillis()-sent<3500) continue;
            liveSent.remove(key);
            prefs().edit().putBoolean(key,remote).apply(); changed=true;
        }
        if(changed) applyLiveVR();
    }
    @Override public void setSgsr(boolean on) { liveChange("gameSgsr",on); }
    @Override public boolean isWindowOpen(int id) { return panels.containsKey(id); }
    private int env = 0;

    /// Al cambiar de ambiente, la barra de la pantalla principal se arma de nuevo (con o sin tamaño y curva)
    @Override public void setEnvironment(int e) {
        nativeSetEnvironment(e);
        nativeSetEnvDim(spaceDim(prefs(),e)/100f);
        Theme.environment(this,e);
        if (e == env) return;
        env = e;
        if(fxOwner>=0) refreshFx(fxOwner);
    }
    @Override public void onDeskRect(boolean visible, float x0, float y0, float x1, float y1) { nativeDeskRect(visible, x0, y0, x1, y1); }

    @Override
    public void closeAllWindows() {
        for (Integer id : new java.util.ArrayList<>(panels.keySet()))
            if (id != TV_ID && id != HUD_ID && id != WRIST_ID && id != GAME_MENU_ID && !toolbars.containsValue(id) && !toolbars2.containsValue(id)) closeWindow(id);
    }

    /// Cada ventana de la Mac flota aparte en la sala (si ya está abierta, no se duplica)
    @Override
    public void openWindow(int id, String app, String title, int w, int h) { openWindow(id, app, title, w, h, 0f); }

    /// wantM: el ancho en metros (una ventana de la Mac que arrastraste al visor: del tamaño que tenía en la Mac)
    private void openWindow(int id, String app, String title, int w, int h, float wantM) {
        if (panels.containsKey(id) || id == TV_ID) return;
        OsLog.i("Ventana de la Mac separada");
        closedRecipe.put(id, new Object[]{app, title, w, h, wantM});   // (VRmin OS: para volver a abrirla con ⌘Z)
        float k = Math.min(1.0f, 1300f / Math.max(w, h));
        int dw = Math.max(400, Math.round(w * k)), dh = Math.max(300, Math.round(h * k));
        if ((id & 0x78000000) == 0x48000000 && w > 0 && h > 0) {
            // Una pantalla sacada tiene proporciones fijas, incluso si es angosta.
            dw = Math.max(1, Math.round(w * k));
            dh = Math.max(1, Math.round(h * k));
        }
        float meters = wantM > 0.15f ? wantM : 1.6f * dw / 1300f;
        // (el monitor virtual, de la misma altura que la pantalla de la Mac: se ve del mismo tamaño; ancho o ultra ancho, más ancho)
        float th = id == WindowUi.MONITOR_ID ? nativePanelHeight(TV_ID) : 0f;
        if (th > 0.2f) meters = th * dw / dh;
        Panel p = createPanel(id, dw, dh, meters, false);
        if (p == null) return;
        nativeSetClosable(id, true);
        nativeSetFxDot(id, true);   // (3D y curva)
        if ((id & WindowUi.DISPLAY_BIT) != 0) nativeSetMacScreen(id);   // (una pantalla de la Mac: como la principal, el láser no la toca)
        p.win = new WindowUi(p.pres.getContext(), new WindowUi.Host() {
            @Override public boolean inVR() { return true; }
            @Override public void close() { closeWindow(id); }
            @Override public void onVideoRect(float x0, float y0, float x1, float y1) { nativePanelRect(id, x0, y0, x1, y1); }
        }, id, app, title, w, h);
        show(p, p.win.view());
        roundCorners(id, p.win.videoView());
        p.win.start();
        // el monitor virtual ancho o ultra ancho, curvado como la pantalla de la Mac (te rodea: curva de 1,5 m de radio)
        if (id == WindowUi.MONITOR_ID && (double) dw / dh >= 1.9) nativeSetCurve(id, Math.min(1f, meters / (1.5f * 2.1f)));
    }

    // ------------------------------------------------------------------ widgets (VRmin OS)
    /// Los widgets que trae VRmin, juntos en un grupo (se mueven todos juntos con su barra), y el dock abajo.
    /// Se ven en la sala; durante un juego no.
    private final Map<Integer, FrameLayout> widgetSlots = new HashMap<>();

    /// La pantalla principal de la Mac (con su menú de escritorio), recién cuando hace falta
    private Panel ensureTv() { return ensureTv(2560, 1600, true); }

    /// La pantalla de la Mac, con un panel de pxW × pxH píxeles (las anchas, de hasta 4096 de ancho: así se ven nítidas)
    private Panel ensureTv(int pxW, int pxH, boolean askShape) {
        Panel tv = panels.get(TV_ID);
        if (tv != null) return tv;
        tv = createPanel(TV_ID, pxW, pxH, 1.25f, true);   // (1,25 m a 1,8 m: como un monitor grande)
        if (tv == null) return null;
        nativeSetClosable(TV_ID, true);
        nativeSetFxDot(TV_ID, true);   // (3D y curva)
        {   // el 3D que elegiste (del menú de los efectos)
            int m3 = prefs().getInt("3dMode", 0);
            if (m3 > 0) {
                nativeSet3DMode(m3);
                nativeSet3DStrength(prefs().getInt("3dStrength", 30) / 100f * MAX_3D);
                if (m3 == 1) Link.I.send("{\"type\":\"depth3d\",\"on\":true}");
            }
        }
        tv.pres.getWindow().setBackgroundDrawable(new ColorDrawable(Color.TRANSPARENT));   // (sin barras negras: ver MenuUi.reportDesk)
        final Panel owner=tv;
        tv.desk = new DeskUi(tv.pres.getContext(), new DeskUi.Host() {
            @Override public void onDeskRect(boolean vis, float x0, float y0, float x1, float y1) { tvDeskRect(vis, x0, y0, x1, y1); }
            @Override public void onVideoSize(int w,int h) {
                if(panels.get(TV_ID)==owner) tvAspect(w,h);
            }
        });
        show(tv, tv.desk.view());
        tv.desk.start();
        ui.postDelayed(() -> windowTipsMaybe(TV_ID), 2500);   // (VRmin OS: qué es cada parte de la ventana, la primera vez)
        // la forma que elegiste (al cerrar la pantalla, la Mac vuelve a la normal; al abrirla, se pide de nuevo)
        if (askShape) DeskUi.askShape(this);
        return tv;
    }


    private java.util.List<Widgets.Info> widgetList = new java.util.ArrayList<>();
    private final Map<Integer, String> widgetTrees = new HashMap<>();   // lo último que mostró cada widget (para volver a armar el grupo)

    // Independent session window. Never restore it from the widget group's layout.
    private static final int PERF_ID = Widgets.BASE_ID + 0x9A;
    private static final String PERF_FILE = "performance.js";
    private TextView perfFps, perfData, perfHeading;
    private final Runnable perfTick = new Runnable() {
        @Override public void run() {
            if (!activityResumed || inGameNow || perfFps == null) return;
            try {
                org.json.JSONObject o = new org.json.JSONObject(nativeWidgetStats());
                String fps = o.optInt("fps") + " FPS  ·  " + o.optInt("hz") + " Hz" + (prefs().getBoolean("saver",false)?" ↓ Eco":"");
                String link = o.optBoolean("connected")
                    ? (o.optBoolean("usb") ? "USB" : "Wi-Fi") + " · " + o.optInt("latency") + " ms · "
                        + String.format(java.util.Locale.US, "%.1f Mbps", o.optDouble("mbps", 0))
                    : (I18n.english() ? "Offline" : "Sin conexión");
                String data = (o.optBoolean("connected") ? "Mac · " + o.optInt("macFps") + " FPS\n" : "") + link + "\n" + (batteryReading == null ? "—" : batteryReading);
                if (!android.text.TextUtils.equals(perfFps.getText(), fps)) perfFps.setText(fps);
                if (!android.text.TextUtils.equals(perfData.getText(), data)) perfData.setText(data);
            } catch (org.json.JSONException ignored) { perfFps.setText("— FPS"); }
            ui.postDelayed(this, 1000);
        }
    };

    private void syncPerformance() {
        ui.removeCallbacks(perfTick);
        if (!activityResumed || inGameNow || perfFps == null) return;
        nativeWidgetStats(); // Discard time spent paused or playing.
        ui.postDelayed(perfTick, 1000);
    }

    private void togglePerformance() {
        if (panels.containsKey(PERF_ID)) { closePanel(PERF_ID); return; }
        Panel p = createPanel(PERF_ID, 340, 190, .34f, false);
        if (p == null) return;
        nativeSetClosable(PERF_ID, true);
        nativeSetCorner(PERF_ID, 22 * DENSITY);
        Context c = p.pres.getContext();
        android.widget.LinearLayout card = new android.widget.LinearLayout(c);
        card.setOrientation(android.widget.LinearLayout.VERTICAL);
        card.setGravity(android.view.Gravity.CENTER_VERTICAL);
        card.setBackground(Ui.glass(c, 22, 220));
        int pad = Ui.dp(c, 18);
        card.setPadding(pad, 0, pad, 0);
        TextView heading=Ui.label(c,I18n.t("Rendimiento"),16,Ui.TEXT,true);
        perfHeading=heading;
        Ui.leadingIcon(heading,"sliders",18,WidgetKit.accentInk());
        heading.setAccessibilityHeading(true);
        card.addView(heading);
        perfFps = Ui.label(c, "— FPS", 24, Ui.TEXT, true);
        perfData = Ui.label(c, I18n.t("Midiendo…"), 15, Ui.TEXT, false);
        perfData.setSingleLine(false);
        perfData.setMaxLines(4);
        card.addView(perfFps);
        card.addView(perfData);
        p.pres.getWindow().setBackgroundDrawable(new ColorDrawable(Color.TRANSPARENT));
        show(p, card);
        syncPerformance();
    }

    private void startWidgets() {
        widgetList = Widgets.builtIn(this);
        // Diagnostics must be explicitly enabled for this session. Do not
        // resurrect either legacy HUD during startup after a failed frame.
        prefs().edit().remove("performanceHud").remove("widget.performance.js").apply();
    }

    private final java.util.Set<String> widgetPermissions=new java.util.HashSet<>();
    private void syncWidgets() {
        syncPerformance();
        Widgets.visible(activityResumed && !inGameNow && panels.containsKey(Widgets.GROUP_ID), !widgetPermissions.isEmpty());
    }

    private void runWidgets(java.util.List<Widgets.Info> list) {
        widgetPermissions.clear();
        for (Widgets.Info w:list) java.util.Collections.addAll(widgetPermissions,w.permissions);
        Widgets.start(this, list, new Widgets.Listener() {
            @Override public void onShow(int id, String tree) {
                if (tree.equals(widgetTrees.put(id, tree))) return;
                FrameLayout slot = widgetSlots.get(id);
                Panel gp = panels.get(Widgets.GROUP_ID);
                if (slot == null || gp == null) return;
                fillSlot(gp.pres.getContext(), slot, id, tree);
            }
            @Override public void onLog(int id, String msg) { }
        }, this::widgetData);
    }

    private void fillSlot(Context c, FrameLayout slot, int id, String tree) {
        slot.removeAllViews();
        if ("null".equals(tree)) { slot.setVisibility(View.GONE); return; }   // (el widget se apagó)
        slot.setVisibility(View.VISIBLE);
        slot.addView(WidgetKit.build(c, tree, a -> Widgets.tap(id, a)));
    }

    /// El grupo de widgets (aparece al agregarlos desde el inicio; el puntito de abajo lo saca)
    private void createWidgetGroup() {
        if (panels.containsKey(Widgets.GROUP_ID)) return;
        java.util.List<Widgets.Info> list = new java.util.ArrayList<>();
        for (Widgets.Info w : widgetList) if (!PERF_FILE.equals(w.file) && isWidgetOn(w.file)) list.add(w);   // (los que agregaste)
        if (list.isEmpty()) { Widgets.stopAll(); return; }
        // tres tamaños (lo dice cada widget): chico 300 × 190, mediano el doble de ancho, alto el doble de alto
        final int cardW = 300, cardH = 190, gap = 14;
        int gw = -gap, maxH = cardH;
        for (Widgets.Info w : list) { gw += slotW(w, cardW, gap) + gap; maxH = Math.max(maxH, slotH(w, cardH, gap)); }
        int gh = 32 + 10 + maxH;
        Panel g = createPanel(Widgets.GROUP_ID, gw, gh, 0.26f * gw / cardW, false);
        if (g == null) return;
        nativeSetClosable(Widgets.GROUP_ID, true);
        nativeSetCorner(Widgets.GROUP_ID, 18 * DENSITY);
        Context c = g.pres.getContext();
        android.widget.LinearLayout col = new android.widget.LinearLayout(c);
        col.setOrientation(android.widget.LinearLayout.VERTICAL);
        String name = prefs().getString("groupName.widgets", "");   // (los grupos no tienen nombre salvo que le pongas uno)
        android.widget.LinearLayout.LayoutParams bp = new android.widget.LinearLayout.LayoutParams(-2, WidgetKit.dp(c, name.isEmpty() ? 6 : 24));
        bp.gravity = android.view.Gravity.CENTER_HORIZONTAL;
        bp.topMargin = WidgetKit.dp(c, name.isEmpty() ? 8 : 0);
        android.widget.LinearLayout header=new android.widget.LinearLayout(c);
        header.setGravity(android.view.Gravity.CENTER);
        header.addView(WidgetKit.groupBar(c,name),bp);
        TextView wall=Ui.label(c,"",13,Ui.ACCENT_TEXT,true);
        Runnable updateWall=()->wall.setText(nativeWallPin(-1)
            ? (I18n.english()?"Unpin":"Soltar") : (I18n.english()?"Pin here":"Fijar acá"));
        updateWall.run();
        wall.setGravity(android.view.Gravity.CENTER);
        wall.setBackground(WidgetKit.panel(c));
        wall.setOnClickListener(v->{
            nativeWallPin(nativeWallPin(-1)?0:1);
            wall.postDelayed(updateWall,350);
        });
        wall.addOnAttachStateChangeListener(new View.OnAttachStateChangeListener(){
            public void onViewAttachedToWindow(View v){ v.postDelayed(updateWall,1500); }
            public void onViewDetachedFromWindow(View v){ v.removeCallbacks(updateWall); }
        });
        header.addView(wall,WidgetKit.dp(c,92),WidgetKit.dp(c,32));
        col.addView(header,-1,WidgetKit.dp(c,32));
        android.widget.LinearLayout row = new android.widget.LinearLayout(c);
        row.setOrientation(android.widget.LinearLayout.HORIZONTAL);
        widgetSlots.clear();
        for (int k = 0; k < list.size(); k++) {
            FrameLayout slot = new FrameLayout(c);
            int wid = list.get(k).id;
            String t = widgetTrees.get(wid);
            if (t != null) fillSlot(c, slot, wid, t); else slot.addView(WidgetKit.build(c, null, null));
            android.widget.LinearLayout.LayoutParams lp = new android.widget.LinearLayout.LayoutParams(WidgetKit.dp(c, slotW(list.get(k), cardW, gap)), WidgetKit.dp(c, slotH(list.get(k), cardH, gap)));
            if (k > 0) lp.leftMargin = WidgetKit.dp(c, gap);
            row.addView(slot, lp);
            widgetSlots.put(wid, slot);
        }
        android.widget.LinearLayout.LayoutParams rp = new android.widget.LinearLayout.LayoutParams(-1, -2);
        rp.topMargin = WidgetKit.dp(c, 10);
        col.addView(row, rp);
        show(g, col);
        runWidgets(list);
        syncWidgets();
    }

    private static int slotW(Widgets.Info w, int cardW, int gap) { return "medium".equals(w.size) ? 2 * cardW + gap : cardW; }
    private static int slotH(Widgets.Info w, int cardH, int gap) { return "tall".equals(w.size) ? 2 * cardH + gap : cardH; }

    // ------------------------------------------------------------------ inicio y centro de control (como visionOS)
    private static final int HOME_ID = Widgets.BASE_ID + 0x82, CHEVRON_ID = Widgets.BASE_ID + 0x83, CONTROL_ID = Widgets.BASE_ID + 0x84;
    private static final int ARC_ID=Widgets.BASE_ID+0x8F;
    private void overview(){
        if(awayAt>0 || panels.containsKey(ARC_ID)) return;
        int total=nativeArcCount();
        if(total==0){ Panel home=panels.get(HOME_ID); if(home!=null) showHome(home); return; }
        Panel p=createPanel(ARC_ID,total>1?500:180,72,total>1?.49f:.18f,false);
        if(p==null) return;
        closePanel(HOME_ID);
        closePanel(CONTROL_ID);
        closePanel(CHEVRON_ID);
        closeFxMenu();
        Context c=p.pres.getContext();
        android.widget.LinearLayout row=new android.widget.LinearLayout(c);
        row.setGravity(android.view.Gravity.CENTER);
        row.setBackground(Ui.glass(c,36,235));
        int pad=Ui.dp(c,10);
        row.setPadding(pad,pad,pad,pad);
        for(int step : (total>1 ? new int[]{-1,0,1} : new int[]{0})){
            String label=step==0?I18n.t("Cerrar"):step<0?
                (I18n.english()?"‹ Previous":"‹ Anterior"):(I18n.english()?"Next ›":"Siguiente ›");
            TextView b=OsScreens.button(c,label,step==0,v->{
                if(step==0) closePanel(ARC_ID); else nativeArcStep(step);
            });
            android.widget.LinearLayout.LayoutParams lp=new android.widget.LinearLayout.LayoutParams(0,-1,1f);
            lp.setMargins(Ui.dp(c,4),0,Ui.dp(c,4),0);
            row.addView(b,lp);
        }
        show(p,row);
    }
    private int homeTab = 0;
    private boolean widgetsHidden = false;
    private static final int GAMES_ID = Widgets.BASE_ID + 0x90, MAC_ID = Widgets.BASE_ID + 0x91, SETTINGS_ID = Widgets.BASE_ID + 0x92,
            BROWSER_ID = Widgets.BASE_ID + 0x93, NOTES_ID = Widgets.BASE_ID + 0x94,
            PLAYER_ID = Widgets.BASE_ID + 0x95, PHOTOS_ID = Widgets.BASE_ID + 0x96, TIPS_ID = Widgets.BASE_ID + 0x97,
            MUSIC_ID = Widgets.BASE_ID + 0x98, FILES_ID = Widgets.BASE_ID + 0x99;
    private BrowserApp browser;

    /// El botón del menú (o mirar el borde de la mano): abre o cierra el inicio delante tuyo
    private void toggleHome() {
        if (loading.active()) return;
        if(panels.containsKey(ARC_ID)){closePanel(ARC_ID);return;}
        if (panels.containsKey(HOME_ID)) { closePanel(HOME_ID); return; }
        closePanel(CONTROL_ID);
        homeTab = 0;
        OsLog.i("Inicio abierto");
        Panel p = createPanel(HOME_ID, 1000, 520, meters(1000, 1.3f), false);
        if (p == null) return;
        showHome(p);
    }

    private void showHome(Panel p) {
        Context c = p.pres.getContext();
        HomeUi.Item[] items;
        if (homeTab == 1) {
            // Cada widget se agrega o se saca tocándolo (los agregados, con el borde ámbar); van todos juntos en un grupo
            items = new HomeUi.Item[widgetList.size()];
            for (int k = 0; k < items.length; k++) {
                Widgets.Info w = widgetList.get(k);
                boolean on = isWidgetOn(w.file);
                String icon = w.file.startsWith("battery") ? "bulb" : w.file.startsWith("performance") ? "stats" : w.file.startsWith("calculator") ? "plus" : "watch";
                items[k] = new HomeUi.Item(icon, I18n.t(widgetName(w.name)), on, () -> { toggleWidget(w); showHome(p); });
            }
        } else if (homeTab == 2) {
            // Los lugares, como los ambientes de visionOS: cada uno con su foto
            int env = prefs().getInt("env", 3);
            int[] all = VRtice.spaces(this,Panos.all());
            if (removingSpaces) all = java.util.Arrays.stream(all).filter(e -> Panos.removable(e) && Panos.available(this,e)).toArray();
            if (all.length == 0) { removingSpaces = false; showHome(p); return; }
            items = new HomeUi.Item[all.length];
            for (int k = 0; k < all.length; k++) {
                final int e = all[k];
                // (los que no vienen en la app: se bajan al elegirlos; mientras, cuánto falta)
                Integer pct = dlPct.get(e);
                String[] inf = Panos.info(e);
                if (inf != null && !Panos.available(this, e) && pct == null)
                    inf = new String[]{inf[0], inf[1] + "\n" + (Panos.sizeMb(this, e) == 0 ? I18n.t("Tocalo para volver a ponerlo") : String.format(I18n.t("Se baja al elegirlo (%d MB)"), Panos.sizeMb(this, e)))};
                String nm = pct != null ? String.format(I18n.t("Bajando %d %%"), pct) : Panos.name(e);
                items[k] = new HomeUi.Item(e == Panos.ROOM ? "eye" : "mountain", nm, e == env, () -> { if (removingSpaces) askRemove(e); else { pickEnvironment(e); showHome(p); } })
                        .image(Panos.thumb(this, e, 1.85f)).info(inf).dl(removingSpaces ? HomeUi.Item.REMOVE : pct != null ? pct : Panos.available(this, e) ? -1 : 101);
            }
        } else {
            // Las apps, como en visionOS (las que todavía no andan, apagadas)
            items = new HomeUi.Item[]{
                    app("gamepad", "Juegos", 0xFFFF5C7A, 0xFFE0244F, GAMES_ID),
                    // (la Mac: abre su tarjeta arriba, en el centro de control, como la pantalla virtual de visionOS)
                    new HomeUi.Item("laptop", I18n.host("Mac"), false, () -> { closePanel(HOME_ID); openControl(true); }).colors(0xFF9AA6BC, 0xFF5A6478),
                    app("globe", "Navegador", 0xFF4FB0FF, 0xFF0A6CFF, BROWSER_ID),
                    app("panel", "Notas", 0xFFFFD866, 0xFFF2B320, NOTES_ID),
                    app("sliders", "Ajustes", 0xFFA6AAB2, 0xFF6C7079, SETTINGS_ID),
                    app("photo", "Fotos", 0xFFFFB347, 0xFFFF5E9C, PHOTOS_ID),
                    app("music", "Música", 0xFFFF6A86, 0xFFFA233B, MUSIC_ID),
                    app("folder", "Archivos", 0xFF6FB8FF, 0xFF2F7BEA, FILES_ID),
                    app("bulb", "Consejos", 0xFFFFDE73, 0xFFF5B700, TIPS_ID),
            };
        }
        show(p, HomeUi.home(c, homeTab, t -> { homeTab = t; removingSpaces = false; showHome(p); }, items, homeTab==0?nativeArcCount():0,this::overview,
                removingSpaces, () -> { removingSpaces = !removingSpaces; showHome(p); }));
    }

    private String lastGameId;   // (el último juego que abriste: su arte en el centro de control)

    /// Un ícono de app del Inicio (id 0: todavía no existe, se ve apagada)
    private HomeUi.Item app(String icon, String name, int c0, int c1, int id) {
        HomeUi.Item it = new HomeUi.Item(icon, I18n.t(name), false, () -> { closePanel(HOME_ID); bringApp(id); }).colors(c0, c1);
        return id == 0 ? it.off() : it;
    }

    private void toggleWidget(Widgets.Info w) {
        if (PERF_FILE.equals(w.file)) { togglePerformance(); return; }
        widgetTrees.remove(w.id);
        prefs().edit().putBoolean("widget." + w.file, !prefs().getBoolean("widget." + w.file, false)).apply();
        widgetSlots.clear();
        closePanel(Widgets.GROUP_ID);
        setWidgetsHidden(false);
    }

    private static String widgetName(String n) {
        switch (n) { case "Clock": return "Reloj"; case "Battery": return "Batería"; case "Performance": return "Rendimiento"; case "Calculator": return "Calculadora"; default: return n; }
    }

    private void setWidgetsHidden(boolean on) {
        widgetsHidden = on;
        if (!cleanStart) prefs().edit().putBoolean("widgetsOn", !on).apply();
        if (on) { widgetSlots.clear(); closePanel(Widgets.GROUP_ID); } else createWidgetGroup();
    }

    /// Tocaste el puntito para cerrar una ventana (lo avisa la parte nativa)
    void onCloseDot(int id) {
        runOnUiThread(() -> {
            if(id==ARC_ID){closePanel(ARC_ID);return;}
            if (id == -1) { onTapOutside(); return; }
            if (id == fxOwner) closeFxMenu();
            // (la pantalla de la Mac con el monitor virtual abierto: primero se avisa que se cierran las dos)
            if (id == TV_ID && panels.containsKey(WindowUi.MONITOR_ID)) {
                alertOwner = TV_ID;   // debajo de la pantalla que se va a cerrar
                showAlert(3, I18n.host("¿Cerrar la pantalla de la Mac?"), I18n.t("El monitor virtual también se va a cerrar."),
                        I18n.t("Cancelar"), I18n.t("Cerrar las dos"), () -> {
                            rememberWin(TV_ID, false);
                            closeWindow(WindowUi.MONITOR_ID);
                            closeTv();
                        });
                return;
            }
            // (sola, también se pregunta: cerrarla sin querer corta lo que estabas haciendo en la Mac)
            if (id == TV_ID) {
                alertOwner = TV_ID;
                showAlert(3, I18n.host("¿Cerrar la pantalla de la Mac?"), I18n.host("La podés volver a abrir desde Mac, en el Inicio."),
                        I18n.t("Cancelar"), I18n.t("Cerrar"), () -> { rememberWin(TV_ID, false); closeTv(); });
                return;
            }
            if (id == TV_ID || (id >= GAMES_ID && id <= FILES_ID)) rememberWin(id, false);   // (la cerraste: la próxima vez no vuelve)
            if (id == TV_ID) closeTv();
            else if (id == Widgets.GROUP_ID) setWidgetsHidden(true);
            else if (id >= Widgets.BASE_ID && id < Widgets.BASE_ID + 0x100) closePanel(id);
            else if (panels.containsKey(id) && panels.get(id).win != null) closeWindow(id);
        });
    }

    /// Miraste hacia arriba (lo avisa la parte nativa): aparece la flechita del centro de control; al bajar la vista, se va
    void onLookUp(boolean up) {
        runOnUiThread(() -> {
            if (!up) { if (!panels.containsKey(CONTROL_ID)) closePanel(CHEVRON_ID); return; }
            if (panels.containsKey(CHEVRON_ID) || panels.containsKey(CONTROL_ID) || loading.active()) return;
            Panel p = createPanel(CHEVRON_ID, 64, 64, 0.07f, false);
            if (p != null) show(p, HomeUi.chevron(p.pres.getContext(), this::openControl));
        });
    }

    /// Miraste hacia abajo: aparece la píldora que mueve todas las ventanas juntas; al levantar la vista, se va
    private static final int MOVE_ALL_ID = Widgets.BASE_ID + 0x87;
    void onLookDown(boolean down) {
        runOnUiThread(() -> {
            if (!down) { closePanel(MOVE_ALL_ID); return; }
            if (panels.containsKey(MOVE_ALL_ID) || panels.containsKey(HOME_ID) || panels.containsKey(CONTROL_ID) || loading.active() || awayAt > 0) return;
            Panel p = createPanel(MOVE_ALL_ID, 140, 56, meters(140, 0.85f), false);
            if (p != null) show(p, HomeUi.movePill(p.pres.getContext()));
        });
    }

    private int displayedMacVolume=-1;
    private long macVolumeChangedAt;
    private boolean ccMac;   // (el centro de control muestra la pantalla virtual de la Mac)

    // ---------------------------------------------------------------- las ventanas durante un juego
    private long awayAt;            // (cuándo se fueron; 0 = están)
    private boolean awaySawGame, awayTv;

    /** Al abrir un juego, todo se va (apps, la pantalla de la Mac y los widgets); vuelve igual al terminar */
    private void windowsAway() {
        if (awayAt > 0) return;
        closePanel(ARC_ID);
        awayAt = SystemClock.uptimeMillis(); awaySawGame = false;
        closePanel(NOTIF_ID);
        awayTv = panels.containsKey(TV_ID);
        if (awayTv) closeTv();   // (la pantalla de la Mac no se sigue mandando durante el juego; vuelve en su lugar)
        closePanel(HOME_ID); closePanel(CONTROL_ID); closePanel(KEYBOARD_ID);
        nativeWindowsAway(true);
        OsLog.i("Juego: las ventanas se van (la pantalla de la Mac estaba " + (awayTv ? "abierta" : "cerrada") + ")");
    }

    private void windowsBack() {
        nativeGameTiming(false);
        awayAt = 0;
        nativeWindowsAway(false);
        if (awayTv) showMacScreen();
        awayTv = false;
        OsLog.i("Juego terminado: las ventanas vuelven como estaban");
    }

    // ---------------------------------------------------------------- notificaciones de la Mac
    private static final int NOTIF_ID = Widgets.BASE_ID + 0x86;
    private final Runnable notifGone = () -> closePanel(NOTIF_ID);

    private String openingNotice="";
    private final Runnable noticeFailed=()->{
        Panel p=panels.get(NOTIF_ID);
        if(p==null || openingNotice.isEmpty()) return;
        openingNotice="";
        show(p,HomeUi.notification(p.pres.getContext(),I18n.english()?"Mac notification":"Aviso de la Mac",
            I18n.english()?"Could not confirm opening. Check your Mac.":"No se pudo confirmar la apertura. Revisá la Mac.",
            true,null,null,notifGone));
        ui.removeCallbacks(notifGone);
        ui.postDelayed(notifGone,4000);
    };

    private void showNotif(org.json.JSONObject o) {
        if (isDestroyed() || isFinishing() || awayAt > 0 || !panels.containsKey(TV_ID)) return;
        String token=o.optString("token");
        if(o.has("result")){
            if(!token.isEmpty() && token.equals(openingNotice)){
                ui.removeCallbacks(noticeFailed);
                if(o.optBoolean("result")) notifGone.run(); else noticeFailed.run();
            }
            return;
        }
        closePanel(NOTIF_ID);
        Panel p=createPanel(NOTIF_ID,410,160,meters(410,1f),false);
        if(p==null) return;
        Context c=p.pres.getContext();
        boolean[] expanded={false};
        Runnable expand=()->{
            if(expanded[0] || panels.get(NOTIF_ID)!=p) return;
            expanded[0]=true;
            nativeExpandNotice();
            Runnable open=token.isEmpty()?null:()->{
                if(panels.get(NOTIF_ID)!=p || !openingNotice.isEmpty()) return;
                openingNotice=token;
                ui.removeCallbacks(notifGone);
                ui.postDelayed(noticeFailed,3000);
                Link.I.send("{\"type\":\"openNotif\",\"text\":"+org.json.JSONObject.quote(token)+"}");
            };
            show(p,HomeUi.notification(c,o.optString("title"),o.optString("body"),true,null,open,notifGone));
            ui.removeCallbacks(notifGone);
            ui.postDelayed(notifGone,11000);
        };
        show(p,HomeUi.notification(c,"","",false,expand,null,notifGone));
        ui.postDelayed(notifGone,6000);
    }

    /** Cambió algo de la conexión: la app Mac (si está abierta) y la pantalla virtual del centro de control */
    private void refreshMacUi() {
        renderApp(MAC_ID);
        Panel cp = panels.get(CONTROL_ID);
        if (cp != null && ccMac) showControl(cp);
    }

    private void openControl() { openControl(false); }

    // ------------------------------------------------------------------ la música de la Mac en el centro de control
    private String macArtUrl = "";
    private android.graphics.Bitmap macArtImg;
    /** La tapa del disco (Spotify da su dirección): se baja una vez y se vuelve a dibujar el centro de control. */
    private android.graphics.Bitmap macArt(String url) {
        if (url == null || url.isEmpty()) return null;
        if (url.equals(macArtUrl)) return macArtImg;
        macArtUrl = url; macArtImg = null;
        new Thread(() -> {
            try {
                java.net.HttpURLConnection h = (java.net.HttpURLConnection) new java.net.URL(url).openConnection();
                h.setConnectTimeout(8000); h.setReadTimeout(8000);
                try (java.io.InputStream in = h.getInputStream()) {
                    android.graphics.Bitmap b = android.graphics.BitmapFactory.decodeStream(in);
                    ui.post(() -> { if (url.equals(macArtUrl)) { macArtImg = b; Panel cp = panels.get(CONTROL_ID); if (cp != null) showControl(cp); } });
                }
            } catch (Exception e) { OsLog.fallo(e); }
        }, "musica-tapa").start();
        return null;
    }
    private void macMusic(String cmd, String app) {
        try { Link.I.send(new org.json.JSONObject().put("type", "music").put("msg", cmd).put("game", app).toString()); } catch (Exception ignored) { }
    }
    /** Lo que suena en la Mac cambió: el centro de control abierto se vuelve a dibujar (si cambió algo que se ve). */
    private void bindPlayback(HomeUi.Control d,boolean artwork) {
        org.json.JSONObject mm = Link.macMusic;
        if (browser != null && browser.media() != null && (browser.media().playing || mm==null || !"playing".equals(mm.optString("state")))) {   // lo que suena en el navegador
            final BrowserApp br = browser;
            d.np = br.media();
            d.npToggle = () -> br.mediaControl("toggle");
            d.npNext = () -> br.mediaControl("next");
            d.npPrev = () -> br.mediaControl("prev");
            d.npDetach = () -> { closePanel(CONTROL_ID); bringApp(PLAYER_ID); };
        } else if (Link.I.isConnected() && mm != null
                && ("playing".equals(mm.optString("state")) || "paused".equals(mm.optString("state")))) {
            // si no, lo que suena en tu Mac (Spotify o Música), como en la app Música
            BrowserApp.Media m = new BrowserApp.Media();
            m.title = mm.optString("title"); m.artist = mm.optString("artist"); m.playing = "playing".equals(mm.optString("state"));
            m.art = mm.optString("art");
            if (artwork) m.image = macArt(m.art);
            final String app = mm.optString("app");
            d.np = m;
            d.npToggle = () -> macMusic("playpause", app);
            d.npNext = () -> macMusic("next", app);
            d.npPrev = () -> macMusic("prev", app);
            d.npDetach = () -> { closePanel(CONTROL_ID); bringApp(PLAYER_ID); };
        }
    }

    private String macMusicKey = "";
    private void onMacMusic() {
        org.json.JSONObject mm = Link.macMusic;
        String k = mm == null ? "" : mm.optString("app") + mm.optString("state") + mm.optString("title") + mm.optString("artist") + mm.optString("art");
        if (k.equals(macMusicKey)) return;
        macMusicKey = k;
        if(panels.containsKey(PLAYER_ID)) renderApp(PLAYER_ID);
        Panel cp = panels.get(CONTROL_ID);
        if (cp != null) showControl(cp);
    }

    /** mac: abre directo en la pantalla virtual de la Mac (conectarse, su tamaño, desconectarse) */
    private void openControl(boolean mac) {
        closePanel(CHEVRON_ID);
        ccMac = mac;
        Panel p = panels.get(CONTROL_ID);
        if (p == null) {
            p = createPanel(CONTROL_ID, HomeUi.controlW(), HomeUi.controlH(), meters(HomeUi.controlW(), 1.0f), false);
            if (p == null) return;
            OsLog.i("Centro de control abierto");
            if (Link.I.isConnected()) macMusic("status", "");   // (qué suena en la Mac: llega enseguida)
        }
        showControl(p);
    }

    private void showControl(Panel p) {
        if(draggingControl==p) return;
        Context c = p.pres.getContext();
        if (ccMac) {   // como en visionOS: la pantalla virtual de la Mac, encima del centro de control
            show(p, HomeUi.macPanel(c, OsScreens.macBody(c, osActions), () -> { ccMac = false; showControl(p); }, () -> closePanel(CONTROL_ID)));
            return;
        }
        android.media.AudioManager am = (android.media.AudioManager) getSystemService(Context.AUDIO_SERVICE);
        final int vs = android.media.AudioManager.STREAM_MUSIC;
        boolean mac = Link.I.isConnected();
        HomeUi.Control d = new HomeUi.Control();
        d.status = controlPower();
        d.connection = mac && Link.I.target()!=null ? Link.I.target().name : I18n.host("Sin Mac");
        // (la Mac y el portal al cuarto real; los ajustes, en la app Ajustes)
        d.toggles = new HomeUi.Toggle[]{
                new HomeUi.Toggle("laptop", I18n.host("Mac"), mac, () -> { ccMac = true; showControl(p); }),
                new HomeUi.Toggle("portal", I18n.t("Portal"), portalNow, () -> { settingsHost.setPortal(!portalNow); showControl(p); }),
                // (las ventanas que quedaron atrás o lejos: también manteniendo el botón de menú)
                new HomeUi.Toggle("recenter", I18n.t("Al frente"), false, () -> { closePanel(CONTROL_ID); nativeRecenter(); }),
        };
        boolean saving = prefs().getBoolean("saver", false);
        d.rows = new HomeUi.Row[]{
                new HomeUi.Row("eye",I18n.t("Cine"),nativeCinemaActive(),()->{
                    if(env==Panos.ROOM || !panels.containsKey(TV_ID)) {
                        showAlert(3,I18n.t("Cine"),I18n.english()?"Open the Mac screen in a virtual space first.":"Primero abrí la pantalla de la Mac en un espacio virtual.",I18n.t("Cancelar"),I18n.t("Aceptar"),()->{});
                        return;
                    }
                    OsLog.i(nativeToggleCinema() ? "Cine: sí" : "Cine: no");
                    refreshFx(TV_ID);
                    showControl(p);
                }),
                new HomeUi.Row("battery", I18n.t("Ahorro de batería"), saving, () -> {
                    settingsHost.setSaver(!prefs().getBoolean("saver", false));
                    showControl(p);
                }),
                new HomeUi.Row("sliders", I18n.t("Ajustes"), false, () -> { closePanel(CONTROL_ID); bringApp(SETTINGS_ID); })
        };
        org.json.JSONObject gst = Link.I.state();
        if (gst != null && gst.optBoolean("game")) {   // el juego abierto
            String gn = gst.optString("gameName");
            d.game = gn.isEmpty() ? I18n.t("Juego") : gn;
            String gid = lastGameId;
            if (gid != null) d.gameArt = OsScreens.gameArt(gid, () -> { Panel cp = panels.get(CONTROL_ID); if (cp != null) showControl(cp); });
            d.gameBack = () -> { closePanel(CONTROL_ID); osActions.backToGame(); };
            d.gameQuit = () -> { closePanel(CONTROL_ID); osActions.quitGame(); };
        }
        bindPlayback(d,true);
        d.macVolume=mac && gst!=null?gst.optInt("outputLevel",-1):-1;
        displayedMacVolume=d.macVolume;
        d.setMacVolume=v->{
            displayedMacVolume=v;
            macVolumeChangedAt=SystemClock.uptimeMillis();
            if(!inGameNow && Link.I.isConnected())
                Link.I.send("{\"type\":\"macvolume\",\"u\":"+(v/100f)+"}");
        };
        d.volume = am.getStreamVolume(vs);
        d.volumeMax = am.getStreamMaxVolume(vs);
        d.setVolume = v -> am.setStreamVolume(vs, v, 0);
        int env = prefs().getInt("env", 3);
        d.envIsRoom = env == 3;
        d.envName = Panos.name(env);
        if (env != Panos.ROOM && !VRtice.slot(env)) {
            d.sound=prefs().getInt("placeSound",40);
            d.setSound=v->{ prefs().edit().putInt("placeSound",v).apply(); nativePlaceSound(v); };
        }
        if (env == Panos.ORBIT) {
            String place="orbit";
            d.quiet=prefs().getBoolean("quietMotion",false);
            d.motion=prefs().getBoolean(place+"Motion",true);
            d.cabin=prefs().getBoolean(place+"Lights",true);
            d.changeOrbit=()->{
                prefs().edit().putBoolean(place+"Motion",d.motion).putBoolean(place+"Lights",d.cabin).apply();
                nativePlaceOptions(env,d.motion,d.cabin);
            };
        }
        if (env == Panos.AURORA || env == Panos.SIROCO || env == Panos.CAVE || env == Panos.CITY || env == Panos.STUDIO || env == Panos.TRAIN) {
            String place=env==Panos.CITY?"ciudad":env==Panos.STUDIO?"estudio":env==Panos.TRAIN?"tren":env==Panos.SIROCO?"siroco":env==Panos.CAVE?"cueva":"aurora";
            d.automatic=prefs().getBoolean(place+"Auto",false);
            d.minute=env==Panos.AURORA?manualTime():prefs().getInt(place+"Minute",env==Panos.CITY?CIUDAD_NIGHT:env==Panos.STUDIO?ESTUDIO_DUSK:env==Panos.TRAIN?TREN_DUSK:env==Panos.CAVE?CUEVA_DUSK:SIROCO_DUSK);
            d.previewLight=env==Panos.CITY?VrActivity::nativeCiudadTime:env==Panos.STUDIO?VrActivity::nativeEstudioTime:env==Panos.TRAIN?VrActivity::nativeTrenTime:env==Panos.SIROCO?VrActivity::nativeSirocoTime:env==Panos.CAVE?VrActivity::nativeCuevaTime:VrActivity::nativeAuroraTime;
            d.changeLight=(time,automatic)-> {
                prefs().edit().putInt(place+"Minute",time).putBoolean(place+"Auto",automatic).apply();
                ui.removeCallbacks(solarClock);
                solarClock.run();
            };
        }
        if (env == Panos.STUDIO || env == Panos.TRAIN) {
            String place=env==Panos.TRAIN?"tren":"estudio";
            d.quiet=prefs().getBoolean("quietMotion",false);
            d.motion=prefs().getBoolean(place+"Motion",true);
            d.lamps=prefs().getBoolean(place+"Lights",true);
            d.setLamps=on->{ prefs().edit().putBoolean(place+"Lights",on).apply(); nativePlaceOptions(env,d.motion,on); showControl(p); };
            if (env == Panos.TRAIN && !d.quiet) d.setMotion=on->{ prefs().edit().putBoolean("trenMotion",on).apply(); nativePlaceOptions(env,on,d.lamps); showControl(p); };
        }
        d.envImage = Panos.thumb(this, env, HomeUi.CC_CARD_W / (float) HomeUi.CC_CARD_H);
        d.blend = prefs().getInt("envBlend", 100);
        d.setBlend = v -> { prefs().edit().putInt("envBlend", v).apply(); nativeSetEnvBlend(v / 100f); };
        d.dim = spaceDim(prefs(),env);
        d.setDim = v -> { prefs().edit().putInt(prefs().getBoolean("spaceDim",false)?"envDim."+env:"envDim", v).apply(); nativeSetEnvDim(v / 100f); };
        d.environment = env;
        d.chooseEnv = chosen -> {
            if (chosen != env) pickEnvironment(chosen);
            showControl(p);
        };
        d.close = () -> closePanel(CONTROL_ID);
        show(p, HomeUi.control(c, d));
    }

    // ---------------------------------------------------------------- lo que suena y las fotos
    private PhotosApp photos;
    private final Runnable compactPoll=new Runnable() {
        @Override public void run(){
            if(!panels.containsKey(PLAYER_ID) || !activityResumed || inGameNow) return;
            if(musicApp==null && Link.I.isConnected()) macMusic("status","");
            ui.postDelayed(this,3000);
        }
    };
    private MusicApp musicApp;
    private FilesApp filesApp;
    private java.util.function.Consumer<Boolean> photosAsk;
    private static final int PHOTOS_REQUEST = 77;

    /** Cambió lo que suena: el centro de control y el reproductor aparte se actualizan */
    private void mediaChanged() {
        Panel cp = panels.get(CONTROL_ID);
        if (cp != null) showControl(cp);
        if (panels.containsKey(PLAYER_ID)) renderApp(PLAYER_ID);
    }

    /** Permiso para leer las fotos del Quest (la primera vez lo pregunta el sistema) */
    private void askPhotos(java.util.function.Consumer<Boolean> ok) {
        String perm = android.os.Build.VERSION.SDK_INT >= 33 ? "android.permission.READ_MEDIA_IMAGES" : android.Manifest.permission.READ_EXTERNAL_STORAGE;
        if (checkSelfPermission(perm) == android.content.pm.PackageManager.PERMISSION_GRANTED) { ok.accept(true); return; }
        photosAsk = ok;
        requestPermissions(new String[]{perm}, PHOTOS_REQUEST);
    }

    // ---------------------------------------------------------------- copiar y pegar con la Mac
    private String clipFromMac;   // (lo último que llegó de la Mac: no se le devuelve)

    /** Como el portapapeles universal: lo que copiás en la Mac se pega en el visor, y al revés (solo texto). */
    private void startClipboard() {
        android.content.ClipboardManager cb = (android.content.ClipboardManager) getSystemService(Context.CLIPBOARD_SERVICE);
        cb.addPrimaryClipChangedListener(() -> {
            android.content.ClipData d = cb.getPrimaryClip();
            if (d == null || d.getItemCount() == 0 || !Link.I.isConnected()) return;
            CharSequence cs = d.getItemAt(0).coerceToText(this);
            String t = cs == null ? "" : cs.toString();
            if (t.isEmpty() || t.equals(clipFromMac) || t.length() > 200000) return;
            try { Link.I.send(new org.json.JSONObject().put("type", "clip").put("text", t).toString()); } catch (Exception ignored) { }
            OsLog.i("Copiado al portapapeles de la Mac (" + t.length() + " letras)");
        });
        Link.clip = o -> {
            String t = o.optString("text");
            if (t.isEmpty()) return;
            clipFromMac = t;
            cb.setPrimaryClip(android.content.ClipData.newPlainText("Mac", t));
        };
    }

    /// Elegir un lugar (tu cuarto o el lago). Al elegir el lago, el ambiente vuelve a verse entero.
    // Los espacios que se bajan al elegirlos: cuánto va de cada uno, y el último que pediste (se pone al terminar)
    private final java.util.Map<Integer, Integer> dlPct = new java.util.HashMap<>();
    private int dlWant = -1;

    private void askDownload(int e) {
        if (Panos.downloading(e)) { dlWant = e; return; }
        if (Panos.sizeMb(this, e) == 0) { startDownload(e); return; }   // (lo habías eliminado, pero sigue en la app)
        showAlert(3, String.format(I18n.t("¿Bajar «%s»?"), Panos.name(e)),
                String.format(I18n.t("Este espacio no viene con la app: se baja una vez (%d MB) y queda guardado en el visor."), Panos.sizeMb(this, e)),
                I18n.t("Cancelar"), I18n.t("Bajar"), () -> startDownload(e));
    }
    private void startDownload(int e) {
        dlWant = e;
        dlPct.put(e, 0);
        refreshSpaces();
        OsLog.i("Bajando el espacio " + Panos.name(e));
        Panos.download(this, e, pct -> { dlPct.put(e, pct); refreshSpaces(); }, ok -> {
            dlPct.remove(e);
            refreshSpaces();
            if (ok) { if (dlWant==e) { int chosen=dlWant; dlWant=-1; pickEnvironment(chosen); } }
            else showAlert(3, I18n.t("No se pudo bajar el espacio"), I18n.t("Revisá la conexión a internet del visor y probá de nuevo."),
                    I18n.t("Cancelar"), I18n.t("Reintentar"), () -> startDownload(e));
        });
    }
    private boolean removingSpaces;   // (el Inicio está mostrando los espacios para eliminarlos)
    private void askRemove(int e) {
        if (Panos.downloading(e)) return;
        boolean mine = VRtice.slot(e);
        int mb = Panos.sizeMb(this, e);
        showAlert(3, String.format(I18n.t(mine ? "¿Borrar «%s» para siempre?" : "¿Eliminar «%s»?"), Panos.name(e)),
                mine ? I18n.t("Es tu escaneo y no hay otra copia: no se puede recuperar.")
                        : mb == 0 ? I18n.t("Podés volver a ponerlo cuando quieras desde Espacios.") : String.format(I18n.t("Podés volver a bajarlo cuando quieras desde Espacios (%d MB)."), mb),
                I18n.t("Cancelar"), I18n.t(mine ? "Borrar" : "Eliminar"), () -> {
                    if (prefs().getInt("env", 3) == e) pickEnvironment(Panos.AURORA);
                    OsLog.i("Espacio eliminado: " + Panos.name(e) + (Panos.remove(this, e) ? "" : " (no se pudo)"));
                    refreshSpaces();
                    Panel cc = panels.get(CONTROL_ID);
                    if (cc != null) showControl(cc);
                });
    }
    /** El Inicio, si está mostrando los espacios: con cuánto va la descarga. */
    private void refreshSpaces() { Panel h = panels.get(HOME_ID); if (h != null && homeTab == 2) showHome(h); }

    private void spaceFailed(int fallback) {
        if(isDestroyed() || isFinishing()) return;
        int previous=Panos.isPlace(fallback) || fallback==Panos.ROOM ? fallback : Panos.AURORA;
        prefs().edit().putInt("env",previous).putInt("lastPlace",Panos.isPlace(previous)?previous:Panos.AURORA).apply();
        setEnvironment(previous);
        Panel cc=panels.get(CONTROL_ID);
        if(cc!=null) showControl(cc);
        refreshSpaces();
        showAlert(3,I18n.english()?"Unable to open this environment":"No se pudo abrir el espacio",
            I18n.english()?"Try another environment or return to your room.":"Probá otro espacio o volvé a tu cuarto.",
            I18n.t("Cancelar"),Panos.name(Panos.ROOM),()->pickEnvironment(Panos.ROOM));
    }

    private void pickEnvironment(int e) {
        final int previous=env;
        if (!Panos.available(this, e)) { askDownload(e); return; }
        dlWant = -1;
        prefs().edit().putInt("env", e).apply();
        if (Panos.isPlace(e)) prefs().edit().putInt("lastPlace", e).apply();
        if (e != 3) { prefs().edit().putInt("envBlend", 100).apply(); nativeSetEnvBlend(1f); }
        Panos.load(this,e,()->{ if(!isDestroyed() && !isFinishing() && prefs().getInt("env",3)==e) setEnvironment(e); },()->spaceFailed(previous));
        if (panels.containsKey(SETTINGS_ID)) renderApp(SETTINGS_ID);
        Panel cc = panels.get(CONTROL_ID);
        if (cc != null) showControl(cc);   // (abierto, seguía con la hora y las luces del lugar anterior)
        OsLog.i("Lugar: " + Panos.name(e));
    }

    /** La perilla cambió con los controles (grip izquierdo + joystick): se guarda y se ve en el centro de control. Hilo de la VR. */
    void onEnvBlend(float b) {
        runOnUiThread(() -> {
            prefs().edit().putInt("envBlend", Math.round(b * 100)).apply();
            Panel p = panels.get(CONTROL_ID);
            if (p != null) showControl(p);
            OsLog.i("Perilla: " + Math.round(b * 100) + " %");
        });
    }

    /// Tamaño en metros para que la letra se vea igual en todas las ventanas, estén más cerca o más lejos
    private static float meters(int dp, float dist) { return dp * 0.00068f * dist; }

    // ------------------------------------------------------------------ ventanitas (como las alertas de visionOS)
    private static final int DIALOG_ID = Widgets.BASE_ID + 0x85;
    private int dialogKind = 0;
    private Runnable dialogCancel;

    /// Tocaste en el aire (fuera de todo): como en visionOS, se cierra el centro de control, y una pregunta abierta
    /// cuenta como Cancelar (la del código de la Mac no, para no perder lo que escribiste)
    private void onTapOutside() {
        closeFxMenu();
        if (panels.containsKey(CONTROL_ID)) { OsLog.i("Toque afuera: se cierra el centro de control"); closePanel(CONTROL_ID); }
        if (panels.containsKey(DIALOG_ID) && dialogKind >= 2 && dialogCancel != null) { OsLog.i("Toque afuera: Cancelar"); dialogCancel.run(); }
    }   // 0 ninguna · 1 el código de la Mac · 2 «la Mac no responde» · 3 otra pregunta

    private int alertOwner = 0;   // (la próxima pregunta se presenta debajo de esta ventana)
    private void showAlert(int kind, String title, String msg, String cancel, String ok, Runnable onOk) { showAlert(kind, title, msg, cancel, ok, null, onOk); }
    private void showAlert(int kind, String title, String msg, String cancel, String ok, Runnable onCancel, Runnable onOk) {
        closePanel(DIALOG_ID);
        pairMac = null;
        nativeSetDialogUnder(alertOwner); alertOwner = 0;
        Panel p = createPanel(DIALOG_ID, OsDialogs.W, OsDialogs.alertH(), meters(OsDialogs.W, 1.0f), false);
        if (p == null) return;
        dialogKind = kind;
        OsLog.i("Ventanita: " + title);
        dialogCancel = () -> { OsLog.i("Ventanita: Cancelar"); closePanel(DIALOG_ID); if (onCancel != null) onCancel.run(); };
        show(p, OsDialogs.alert(p.pres.getContext(), title, msg, cancel, ok,
                dialogCancel,
                () -> { OsLog.i("Ventanita: " + ok); closePanel(DIALOG_ID); onOk.run(); }));
    }

    // Emparejar con una Mac nueva: el código que muestra la Mac
    private String pairMac = null;
    private boolean pairWrong = false, pairChecking = false;
    private final StringBuilder pairDigits = new StringBuilder();

    private void showPair(String mac, boolean wrong) {
        if (mac == null) {   // (ya está: se emparejó)
            if (pairMac != null) { OsLog.i("Código correcto: emparejada"); pairMac = null; closePanel(DIALOG_ID); }
            return;
        }
        boolean shake = wrong && pairChecking;
        if (!mac.equals(pairMac) || wrong) pairDigits.setLength(0);
        pairWrong = wrong;
        pairChecking = false;
        if (pairMac == null || dialogKind != 1 || !panels.containsKey(DIALOG_ID)) {
            closePanel(DIALOG_ID);
            nativeSetDialogUnder(panels.containsKey(CONTROL_ID)?CONTROL_ID:MAC_ID);
            Panel p = createPanel(DIALOG_ID, OsDialogs.W, OsDialogs.pairH(), meters(OsDialogs.W, 1.0f), false);
            if (p == null) return;
            dialogKind = 1;
            connectAt = 0;   // (la Mac contestó: no hace falta el aviso de «no responde»)
            OsLog.i("Ventanita del código abierta para " + mac);
        }
        pairMac = mac;
        if (wrong) OsLog.i("Código incorrecto");
        renderPair(shake);
    }

    private void renderPair(boolean shake) {
        Panel p = panels.get(DIALOG_ID);
        if (p == null || pairMac == null) return;
        show(p, OsDialogs.pair(p.pres.getContext(), pairMac, pairDigits.toString(), pairWrong, pairChecking, shake,
                k -> {
                    if (k.equals("⌫")) { if (pairDigits.length() > 0) pairDigits.setLength(pairDigits.length() - 1); }
                    else if (pairDigits.length() < 6) { pairDigits.append(k); pairWrong = false; }
                    if (pairDigits.length() == 6) { submitPair(); return; }   // (con el sexto número se manda solo)
                    renderPair(false);
                },
                () -> {
                    OsLog.i("Emparejar: Cancelar");
                    pairMac = null; pairDigits.setLength(0);
                    Link.I.cancelPairing();
                    closePanel(DIALOG_ID);
                    appKey = ""; refreshMacUi();
                },
                this::submitPair));
    }

    private void submitPair() {
        if (pairDigits.length() != 6 || pairChecking) return;
        pairChecking = true;
        OsLog.i("Código mandado a la Mac");
        Link.I.submitCode(pairDigits.toString());
        renderPair(false);
    }

    // Conectar a mano: si en 10 s la Mac no contesta (ni pide el código), se avisa
    private long connectAt = 0;
    private void watchConnect(Link.Mac m) {
        final long at = SystemClock.uptimeMillis();
        connectAt = at;
        ui.postDelayed(() -> {
            if (connectAt != at || Link.I.isConnected() || pairMac != null) return;
            connectAt = 0;
            macTapTime = 0;
            nativeMacTiming(false);
            OsLog.i("La Mac no responde: " + m.name);
            showAlert(2, I18n.host("La Mac no responde"), I18n.host("¿Está abierto VRmin Host en la Mac, en la misma red?"),
                    I18n.t("Cancelar"), I18n.t("Reintentar"), () -> osActions.disconnect(), () -> osActions.connect(m));
        }, 10000);
    }

    /// La pantalla de la Mac toma la forma de su imagen (sin espacio vacío: la barrita queda pegada abajo). Como en visionOS,
    /// las anchas son más grandes y se curvan a tu alrededor (la curva centrada en vos, a la distancia a la que aparece).
    private float tvAspectNow = 0;
    private static native void nativeStretchDisplay(float aspect);
    private void tvAspect(int videoW,int videoH) {
        Panel tv = panels.get(TV_ID);
        float a=videoW/(float)videoH;
        if(tv==null || a<=.2f) return;
        boolean direct=a>=1.9f && videoW>=960 && videoW<=4096 && videoH>=270;
        int wantW=direct?videoW:(a>=1.9f?4096:2560);
        int wantH=direct?videoH:Math.round(wantW/a)&~1;
        boolean resize=direct ? tv.w!=wantW || tv.h!=wantH :
            Math.abs(tv.w-wantW)>16 || Math.abs(tv.h-wantH)>16;
        boolean sameShape=Math.abs(a-tvAspectNow)<.01f;
        if(!resize && sameShape) return;
        float previousCurve=sameShape?nativeGetCurve(TV_ID):-1f;
        tvAspectNow=a;
        // al cambiar de forma, la pantalla mantiene su alto (la que agrandaste o achicaste, se queda de ese alto)
        float keepH = nativePanelHeight(TV_ID);
        if (keepH < 0.3f || keepH > 3f) keepH = 1.0f;
        if (resize) {
            nativePrepareDisplaySwap(TV_ID);
            Panel old = panels.remove(TV_ID);
            if (old != null) {
                if (old.desk != null) { old.desk.dispose(); old.desk = null; }   // (sin apagar la pantalla en la Mac)
                release(old);
                nativeDestroyPanel(TV_ID);
            }
            tv = ensureTv(wantW, wantH, false);
            if (tv == null) { nativePrepareDisplaySwap(-1); return; }
        }
        float widthM = keepH * a;
        float curve = sameShape ? previousCurve : a < 1.9f ? 0f : Math.min(1f, widthM / (1.5f * 2.1f));   // (las anchas te rodean: curva de 1,5 m de radio)
        tv.cropW = tv.w; tv.cropH = tv.h;
        nativeSetCrop(TV_ID, tv.w, tv.h, widthM, curve);
        refreshFx(TV_ID);   // (el menú de efectos abierto: la curva que tiene ahora)
        OsLog.i("Pantalla de la Mac: forma " + String.format(java.util.Locale.US, "%.2f", a) + " · " + tv.w + "×" + tv.h + " px · " + widthM + " m" + (curve > 0 ? " · curva" : ""));
    }
    /// Dónde está la imagen dentro de lo que se ve de la ventana (DeskUi la mide sobre el panel entero)
    private void tvDeskRect(boolean vis, float x0, float y0, float x1, float y1) {
        Panel tv = panels.get(TV_ID);
        if (tv != null && tv.cropW > 0) {
            float ox = (tv.w - tv.cropW) / 2f / tv.w, oy = (tv.h - tv.cropH) / 2f / tv.h, kx = tv.w / (float) tv.cropW, ky = tv.h / (float) tv.cropH;
            x0 = (x0 - ox) * kx; x1 = (x1 - ox) * kx; y0 = (y0 - oy) * ky; y1 = (y1 - oy) * ky;
        }
        nativeDeskRect(vis, x0, y0, x1, y1);
    }

    // ---------------------------------------------------------------- las ventanas que tenías abiertas
    /// Como en visionOS: al volver a entrar, las apps y la pantalla de la Mac que dejaste abiertas vuelven a su lugar
    private java.util.Set<String> openWins() { return new java.util.HashSet<>(prefs().getStringSet("openWins", new java.util.HashSet<>())); }
    private boolean cleanStart;

    private void chooseWorkspace() {
        if (isFinishing() || isDestroyed()) return;
        if (cleanStart) { startWorkspace(false); return; }
        java.util.Set<String> saved=openWins();
        java.util.List<String> names=new java.util.ArrayList<>();
        String[] apps={"Juegos","Mac","Ajustes","Navegador","Notas",null,"Fotos","Consejos","Música","Archivos"};
        for(int id=GAMES_ID;id<=FILES_ID;id++) {
            if(id!=PLAYER_ID && saved.contains(Integer.toHexString(id))) names.add(I18n.t(apps[id-GAMES_ID]));
        }
        if(prefs().getBoolean("widgetsOn",false)) {
            for(Widgets.Info w:widgetList) if(isWidgetOn(w.file)) { names.add("Widgets"); break; }
        }
        if(names.isEmpty()) { startWorkspace(false); return; }
        if(panels.containsKey(DIALOG_ID) || panels.containsKey(HOME_ID) || inGameNow || loading.active()) {
            startWorkspace(false);
            return;
        }
        boolean en=I18n.english();
        String summary=android.text.TextUtils.join(" · ",names)+"\n\n"+
                (en?"Starting fresh closes these windows and keeps your data.":"Empezar de cero cierra estas ventanas y conserva tus datos.");
        nativeSetDialogUnder(0);
        Panel p=createPanel(DIALOG_ID,OsDialogs.W,OsDialogs.alertH(),meters(OsDialogs.W,1f),false);
        if(p==null) { startWorkspace(false); return; }
        dialogKind=3;
        dialogCancel=()->{closePanel(DIALOG_ID);startWorkspace(false);};
        show(p,OsDialogs.alert(p.pres.getContext(),en?"Resume your session?":"¿Retomar la sesión?",
            summary,en?"Start fresh":"Empezar de cero",en?"Resume":"Continuar",
            ()->{
                closePanel(DIALOG_ID);
                prefs().edit().remove("openWins").putBoolean("widgetsOn",false).apply();
                startWorkspace(false);
            },()->{closePanel(DIALOG_ID); startWorkspace(true);}));
    }

    private void startWorkspace(boolean resume) {
        widgetsHidden=!resume || !prefs().getBoolean("widgetsOn",false);
        if(!widgetsHidden) createWidgetGroup();
        if((!resume || !restoreWins()) && !panels.containsKey(HOME_ID) && !inGameNow && !loading.active()) toggleHome();
        ui.postDelayed(this::introTipsMaybe,2500);
    }
    private void rememberWin(int id, boolean open) {
        if (cleanStart) return;
        java.util.Set<String> s = openWins();
        String k = Integer.toHexString(id);
        if (open ? s.add(k) : s.remove(k)) prefs().edit().putStringSet("openWins", s).apply();
    }
    private volatile boolean restoreTv;   // (la pantalla de la Mac vuelve cuando la Mac se conecta)
    private boolean restoreWins() {
        boolean any = false;
        for (String k : openWins()) {
            int id;
            try { id = (int) Long.parseLong(k, 16); } catch (NumberFormatException e) { continue; }
            if (id == TV_ID) continue; // Solo una conexión elegida abre el escritorio
            if (id < GAMES_ID || id > FILES_ID || id == PLAYER_ID || panels.containsKey(id)) continue;
            openApp(id);
            nativeRestorePanel(id);
            any = true;
        }
        OsLog.i("Ventanas que estaban abiertas: " + openWins());
        if (restoreTv) restoreTvNow();
        return any;
    }
    private void restoreTvNow() {
        if (!restoreTv || !Link.I.isConnected()) return;
        restoreTv = false;
        if (!panels.containsKey(TV_ID)) showMacScreen();
    }

    /// La pantalla de la Mac (se abre como ventana; si ya estaba, se trae delante)
    private void showMacScreen() {
        rememberWin(TV_ID, true);
        if (panels.containsKey(TV_ID)) { nativeResetPanel(TV_ID); return; }
        ensureTv();
    }

    private boolean isWidgetOn(String file) { return PERF_FILE.equals(file) ? panels.containsKey(PERF_ID) : prefs().getBoolean("widget." + file, false); }
    private void setWidget(String file, boolean on) {
        for (Widgets.Info w : widgetList) if (w.file.equals(file) && isWidgetOn(file) != on) { toggleWidget(w); return; }
    }

    // ------------------------------------------------------------------ las pantallas de VRmin OS (Juegos, Mac, Ajustes)
    private String appKey = "";
    private SettingsApp settingsApp;
    private Context settingsCtx;
    private boolean portalNow = false;
    private final SettingsApp.Host settingsHost = new SettingsApp.Host() {
        @Override public Boolean guion() { return guionPanel != null ? Boolean.TRUE : guionFile().isFile() ? Boolean.FALSE : null; }
        @Override public void setGuion(boolean on) { VrActivity.this.setGuion(on); }
        @Override public void arrange(boolean undo) {
            if(undo) { if("1".equals(nativeLayoutSlot(5,0,null))) nativeUndo(); }
            else nativeLayoutSlot(1,0,null);
        }
        @Override public String workspace(int slot,boolean save) {
            boolean en=I18n.english();
            String key="workspace."+slot;
            try {
                if(save) {
                    org.json.JSONObject o=new org.json.JSONObject();
                    org.json.JSONObject layout=new org.json.JSONObject();
                    org.json.JSONObject macWindows=new org.json.JSONObject();
                    if(Link.I.target()!=null) o.put("host",Link.I.target().name);
                    for(int id:panels.keySet()) {
                        Panel panel=panels.get(id);
                        if(panel!=null && panel.win!=null && id!=WindowUi.MONITOR_ID) {
                            Object[] info=closedRecipe.get(id);
                            if(info==null) continue;
                            macWindows.put(""+id,new org.json.JSONObject().put("app",info[0]).put("title",info[1]));
                        } else if(id!=WindowUi.MONITOR_ID && id!=TV_ID && id!=Widgets.GROUP_ID && (id<GAMES_ID || id>FILES_ID || id==SETTINGS_ID || id==PLAYER_ID)) continue;
                        String pose=nativeLayoutSlot(0,id,null);
                        if(!pose.isEmpty()) layout.put(""+id,pose);
                    }
                    if(layout.length()==0) return en?"Open a window first":"Primero abrí una ventana";
                    org.json.JSONArray widgets=new org.json.JSONArray();
                    for(Widgets.Info w:widgetList) if(!PERF_FILE.equals(w.file) && isWidgetOn(w.file)) widgets.put(w.file);
                    o.put("windows",macWindows).put("layout",layout).put("light",prefs().getInt("light",50)).put("widgets",widgets)
                        .put("cinema",nativeCinemaActive());
                    prefs().edit().putString(key,o.toString()).apply();
                    return (en?"Saved · ":"Guardado · ")+layout.length();
                }
                org.json.JSONObject o=new org.json.JSONObject(prefs().getString(key,"{}"));
                int light=o.getInt("light");prefs().edit().putInt("light",light).apply();nativeSetLight(light/50f);
                org.json.JSONObject layout=o.getJSONObject("layout");
                nativeLayoutSlot(6,0,null);
                java.util.Iterator<String> keys=layout.keys();
                int count=0,missing=0;boolean needMac=false;
                org.json.JSONObject windows=o.optJSONObject("windows");
                boolean same=Link.I.isConnected() && (!o.has("host") || Link.I.target()!=null && o.optString("host").equals(Link.I.target().name));
                while(keys.hasNext()) {
                    String k=keys.next();int id=Integer.parseInt(k);
                    if(id==TV_ID || id==WindowUi.MONITOR_ID || windows!=null && windows.has(k)) {
                        if(!same) {needMac=true;continue;}
                    }
                    if(id==WindowUi.MONITOR_ID) {
                        if(!panels.containsKey(id)) osActions.addDisplay();
                    } else if(windows!=null && windows.has(k)) {
                        org.json.JSONObject spec=windows.getJSONObject(k);
                        org.json.JSONObject found=WorkspaceControls.matchWindow(Link.I.state(),spec,id);
                        if(found==null){ missing++;continue; }
                        int currentId=found.getInt("id");
                        id=currentId;
                        if(!panels.containsKey(id)) openWindow(id,found.optString("app"),found.optString("title"),found.getInt("w"),found.getInt("h"));
                    } else if(id==TV_ID) {
                        if(!panels.containsKey(id)) showMacScreen();
                    } else if(id==Widgets.GROUP_ID) {
                        org.json.JSONArray ws=o.getJSONArray("widgets");
                        for(int i=0;i<ws.length();i++) VrActivity.this.setWidget(ws.getString(i),true);
                        if(widgetsHidden) setWidgetsHidden(false);
                    } else if(id>=GAMES_ID && id<=FILES_ID && !panels.containsKey(id)) openApp(id);
                    if("1".equals(nativeLayoutSlot(4,id,layout.getString(k)))) count++;
                    else missing++;
                }
                if(!needMac && nativeCinemaActive()!=o.optBoolean("cinema")) nativeToggleCinema();
                return (en?"Restored · ":"Recuperadas · ")+count+(needMac?(en?" · Connect the saved Mac":" · Conectá la Mac guardada"):"")+
                    (missing>0?(en?" · Unavailable or locked · ":" · No disponibles o bloqueadas · ")+missing:"");
            } catch(Exception e){ return en?"Workspace unavailable":"Espacio de trabajo no disponible"; }
        }
        @Override public EnergyHistory history() { return energyHistory; }
        @Override public android.content.SharedPreferences prefs() { return VrActivity.this.prefs(); }
        @Override public MenuUi.Host menuHost() { return VrActivity.this; }
        @Override public void setEnvironment(int env) { osActions.setEnvironment(env); }
        @Override public void setOpacity(float a) { osActions.setOpacity(a); }
        @Override public void setRealHands(boolean on) { osActions.setRealHands(on); }
        @Override public void setDeskQuality(int maxW, int fps) { osActions.setDeskQuality(maxW, fps); }
        @Override public boolean portalOn() { return portalNow; }
        @Override public void setPortal(boolean on) { portalNow = on; VrActivity.this.setPortal(on); if (on) showPortalHint(); else closePortalHint(); }
        @Override public boolean widgetOn(String file) { return isWidgetOn(file); }
        @Override public void setWidget(String file, boolean on) { VrActivity.this.setWidget(file, on); }
        @Override public void openMacApp() { bringApp(MAC_ID); }
        @Override public void setLight(boolean on) {
            WidgetKit.light = on;
            prefs().edit().putBoolean("lightTheme", on).apply();
            restyleAll();
            refresh();
        }
        @Override public void setSaver(boolean on) {
            prefs().edit().putBoolean("saver", on).apply(); nativeSetSaver(on);
            if (Link.I.isConnected()) DeskUi.sendCfg(VrActivity.this);   // (las imágenes de la Mac: hasta 72 por segundo con el ahorro)
        }
        @Override public void setAccent(int i) {
            WidgetKit.setAccent(i);
            prefs().edit().putInt("accent", i).putInt("laserCol", i).apply();
            nativeSetLaser(i, Math.max(0.15f, prefs().getInt("laserK", 60) / 60f));
            refresh();
            restyleAll();
            for(int id:new int[]{GAMES_ID,MAC_ID,PLAYER_ID}) if(panels.containsKey(id)) renderApp(id);
            if(musicApp!=null) musicApp.recolor();
            if(perfHeading!=null) Ui.leadingIcon(perfHeading,"sliders",18,WidgetKit.accentInk());
            Panel control=panels.get(CONTROL_ID);
            if(control!=null) showControl(control);
            if(fxOwner>=0) refreshFx(fxOwner);
        }
        @Override public void report() { if (Link.I.state() != null) Link.I.send("{\"type\":\"report\"}"); }
        @Override public void quitApp() { VrActivity.this.quitApp(); }
        @Override public void refresh() {
            int tab=0,offset=0;
            if(settingsApp!=null){
                tab=settingsApp.selectedTab();
                offset=settingsApp.selectedOffset();
                settingsApp.dispose();
                settingsApp=null;
            }
            renderApp(SETTINGS_ID);
            if(settingsApp!=null) settingsApp.restoreTab(tab,offset);
        }
        @Override public void showTips() {
            prefs().edit().putBoolean("tipsIntro", false).putBoolean("tipsWindow", false).apply();
            closePanel(SETTINGS_ID);
            introTipsMaybe();
        }
    };

    /// Una ventana de tamaño libre: su contenido ocupa el rectángulo del medio que se ve (y se acomoda cuando lo cambiás)
    private void showCropped(Panel p, View content) {
        FrameLayout wrap = new FrameLayout(p.pres.getContext());
        wrap.addView(content, new FrameLayout.LayoutParams(p.cropW, p.cropH, android.view.Gravity.CENTER));
        p.cropView = content;
        show(p, wrap);
    }

    /** Cambiaste el tamaño de una ventana de tamaño libre (tirando de una esquina). Llega en el hilo de la VR. */
    void onPanelCrop(int id, int cw, int ch) {
        runOnUiThread(() -> {
            Panel p = panels.get(id);
            if (p == null || p.cropView == null) return;
            p.cropW = cw; p.cropH = ch;
            p.cropView.setLayoutParams(new FrameLayout.LayoutParams(cw, ch, android.view.Gravity.CENTER));
            prefs().edit().putInt("size.w." + id, Math.round(cw / DENSITY)).putInt("size.h." + id, Math.round(ch / DENSITY)).apply();
        });
    }

    /** Un video en pantalla completa: la ventana toma su forma, con la misma altura (si no entra, más baja); 0 = vuelve a la de antes */
    private void videoShape(int id, float aspect) {
        Panel p = panels.get(id);
        if (p == null || p.cropView == null) return;
        int cw, ch;
        if (aspect > 0) {
            if (p.shapeW == 0) { p.shapeW = p.cropW; p.shapeH = p.cropH; }
            ch = p.cropH; cw = Math.round(ch * aspect);
            if (cw > p.w) { cw = p.w; ch = Math.round(cw / aspect); }
            if (ch > p.h) { ch = p.h; cw = Math.round(ch * aspect); }
        } else {
            if (p.shapeW == 0) return;
            cw = p.shapeW; ch = p.shapeH; p.shapeW = p.shapeH = 0;
        }
        cw &= ~1; ch &= ~1;
        p.cropW = cw; p.cropH = ch;
        p.cropView.setLayoutParams(new FrameLayout.LayoutParams(cw, ch, android.view.Gravity.CENTER));
        nativeSetFreeform(id, cw, ch);
        OsLog.i("Video en pantalla completa: la ventana toma su forma (" + cw + " × " + ch + ")");
    }

    /// Abre una app; si ya estaba abierta, la trae delante tuyo (como en visionOS)
    private void bringApp(int id) {
        if (panels.containsKey(id)) { nativeResetPanel(id); OsLog.i("App traída al frente: " + Integer.toHexString(id)); return; }
        openApp(id);
    }

    private void openApp(int id) {
        if (panels.containsKey(id)) { nativeResetPanel(id); return; }
        // ancho y alto en dp; la distancia sale de la parte nativa (Juegos y Navegador 1,5 m · Mac y Notas 1,4 m · Ajustes 1,25 m)
        int w = id == GAMES_ID || id == BROWSER_ID ? 1000 : id == PHOTOS_ID ? 960 : id == TIPS_ID ? 900 : id == FILES_ID ? 860 : id == MUSIC_ID ? 420 : id == NOTES_ID ? 740 : id == PLAYER_ID ? 250 : id == SETTINGS_ID ? 940 : 560;
        int h = id == GAMES_ID || id == BROWSER_ID ? 660 : id == PHOTOS_ID ? 660 : id == TIPS_ID ? 600 : id == FILES_ID ? 580 : id == MUSIC_ID ? 520 : id == NOTES_ID ? 520 : id == MAC_ID ? 470 : id == PLAYER_ID ? 230 : id == SETTINGS_ID ? 640 : 520;   // (Mac: lo justo)
        float dist = id == GAMES_ID || id == BROWSER_ID || id == PHOTOS_ID ? 1.5f : id == NOTES_ID || id == MAC_ID ? 1.4f : id == PLAYER_ID ? 1.1f : 1.25f;
        final boolean free = id == BROWSER_ID || id == NOTES_ID;   // (como Safari en visionOS: se agrandan libremente, sin forma fija)
        int bw = free ? 1700 : w, bh = free ? 1200 : h;
        Panel p = createPanel(id, bw, bh, meters(bw, dist), false);
        OsLog.i("App abierta: " + Integer.toHexString(id) + (id == GAMES_ID ? " Juegos" : id == BROWSER_ID ? " Navegador" : id == NOTES_ID ? " Notas" : id == PHOTOS_ID ? " Fotos"
                : id == MUSIC_ID ? " Música" : id == FILES_ID ? " Archivos" : id == SETTINGS_ID ? " Ajustes" : id == TIPS_ID ? " Consejos" : ""));
        if (p != null && free) {
            int cw = prefs().getInt("size.w." + id, w), ch = prefs().getInt("size.h." + id, h);   // (el tamaño que le habías dado)
            p.cropW = Math.round(Math.min(bw, cw) * DENSITY); p.cropH = Math.round(Math.min(bh, ch) * DENSITY);
            nativeSetFreeform(id, p.cropW, p.cropH);
        }
        if (p == null) return;
        if (id != PLAYER_ID) rememberWin(id, true);
        nativeSetClosable(id, true);
        nativeSetCorner(id, 36 * DENSITY);   // (el redondeo de su vidrio: las esquinas para el tamaño lo siguen)
        appKey = "";
        if (id == BROWSER_ID) {
            browser = new BrowserApp(p.pres.getContext(), new BrowserApp.Host() {
                @Override public void keyboard(KeyboardUi.Target t) { localKeyboard(t); }
                @Override public void videoShape(float a) { VrActivity.this.videoShape(BROWSER_ID, a); }
            }, prefs().getString("browserUrl", ""));
            browser.onMedia(this::mediaChanged);
            showCropped(p, browser.view());
            return;
        }
        if (id == NOTES_ID) { notesApp=new NotesApp(p.pres.getContext(),this::localKeyboard); showCropped(p,notesApp.view()); return; }
        // (de tamaño fijo: van enteras; showCropped es para las de tamaño libre, y acá quedaban de 0 × 0, invisibles)
        if (id == TIPS_ID) { show(p, new TipsApp(p.pres.getContext()).view()); return; }
        if (id == MUSIC_ID) { musicApp = new MusicApp(p.pres.getContext(),()->{closePanel(MUSIC_ID);bringApp(PLAYER_ID);}); show(p, musicApp.view()); return; }
        if (id == FILES_ID) { filesApp = new FilesApp(p.pres.getContext()); show(p, filesApp.view()); return; }
        if (id == PHOTOS_ID) {
            photos = new PhotosApp(p.pres.getContext(), new PhotosApp.Host() {
                @Override public void askQuestPhotos(java.util.function.Consumer<Boolean> ok) { askPhotos(ok); }
                @Override public void spatial(java.nio.ByteBuffer rgba, int w, int h, byte[] depth, int dw, int dh, float[] r) {
                    if (rgba == null) { nativeSetSpatial(PHOTOS_ID, null, 0, 0, null, 0, 0, 0, 0, 0, 0); return; }
                    nativeSetSpatial(PHOTOS_ID, rgba, w, h, depth, dw, dh, r[0], r[1], r[2], r[3]);
                }
                @Override public void swipes(boolean on) { nativeSwipePanel(on ? PHOTOS_ID : -1); }
            });
            show(p, photos.view());
            return;
        }
        renderApp(id);
    }

    /// El teclado del visor escribe en algo del Quest (target), o se cierra (null)
    private void localKeyboard(KeyboardUi.Target target) {
        KeyboardUi.local = target;
        if (target != null) LocalInput.last = target;
        if (target == null) { closeKeyboard(); return; }
        if (!panels.containsKey(KEYBOARD_ID)) openKeyboard(lastTouched == BROWSER_ID || lastTouched == NOTES_ID ? lastTouched : panels.containsKey(BROWSER_ID) ? BROWSER_ID : NOTES_ID);
    }

    private void renderApp(int id) {
        Panel p = panels.get(id);
        if (p == null) return;
        Context c = p.pres.getContext();
        if (id == PLAYER_ID) {
            HomeUi.Control playback=new HomeUi.Control();
            bindPlayback(playback,true);
            show(p,HomeUi.player(c,playback.np,playback.npPrev,playback.npToggle,playback.npNext));
            if(!ui.hasCallbacks(compactPoll)) ui.postDelayed(compactPoll,3000);
            return;
        }
        if (id == SETTINGS_ID) {   // la app Ajustes: se arma una vez (guarda la sección y la búsqueda); después se actualiza
            if (settingsApp == null || settingsCtx != c) {
                if (settingsApp != null) settingsApp.dispose();
                settingsApp = new SettingsApp(c, settingsHost);
                settingsCtx = c;
                show(p, settingsApp.view());
            } else settingsApp.refresh();
            return;
        }
        View v = id == GAMES_ID ? OsScreens.games(c, Link.I.state(), osActions) : OsScreens.mac(c, osActions);
        show(p, v);
    }

    /// A la Mac le falta el permiso de Accesibilidad: se avisa una vez por conexión, y el aviso se va solo al aceptarlo
    private boolean mouseWarned = false;
    private void mouseWarning(org.json.JSONObject st) {
        boolean missing = st != null && Link.I.isConnected() && !Link.I.windowsHost() && st.optBoolean("desk") && !st.optString("mouseErr").isEmpty();
        if (!missing) { if (dialogKind == 4 && st != null && st.optString("mouseErr").isEmpty()) closePanel(DIALOG_ID); return; }
        if (mouseWarned || inGameNow || panels.containsKey(DIALOG_ID)) return;
        mouseWarned = true;
        showAlert(4, I18n.t("Falta un permiso en tu Mac"),
                st.optString("mouseErr"),   // (lo dice la Mac: el permiso se llama distinto según su macOS)
                null, I18n.t("Entendido"), () -> { });
    }
    /// La Mac mandó su estado: se actualizan las pantallas abiertas (solo si cambió lo que muestran)
    private void refreshApps() {
        restoreTvNow();
        org.json.JSONObject st = Link.I.state();
        mouseWarning(st);
        if (awayAt > 0) {   // ¿terminó el juego (o no llegó a abrirse)? las ventanas vuelven
            boolean g = st != null && st.optBoolean("game");
            if (g) awaySawGame = true;
            else if (awaySawGame || st == null || (!st.optBoolean("busy") && SystemClock.uptimeMillis() - awayAt > 120000)) windowsBack();
        }
        String key = (st == null ? "" : st.optJSONArray("games") + "|" + st.optBoolean("busy") + st.optBoolean("game") + st.optString("gameName")
                + + st.optDouble("ultrawide", 0) + st.optString("ultrawideErr") + st.optString("mouseErr"))
                + "|" + Link.I.isConnected() + Link.I.macs().size() + (Link.I.target() == null ? "" : Link.I.target().name);
        Panel controls=panels.get(CONTROL_ID);
        if(controls!=null && !ccMac && draggingControl!=controls &&
                SystemClock.uptimeMillis()-macVolumeChangedAt>1100 &&
                displayedMacVolume!=(st!=null && Link.I.isConnected()?st.optInt("outputLevel",-1):-1))
            showControl(controls);
        if (key.equals(appKey)) return;
        appKey = key;
        if (panels.containsKey(GAMES_ID)) renderApp(GAMES_ID);
        if (panels.containsKey(MAC_ID)) renderApp(MAC_ID);
        Panel cp = panels.get(CONTROL_ID);
        if (cp != null && ccMac) showControl(cp);
    }

    private final OsScreens.Actions osActions = new OsScreens.Actions() {
        @Override public void play(String gameId, org.json.JSONObject warn) {
            if (warn == null) { open(gameId, false); return; }
            alertOwner = GAMES_ID;   // (la Mac puede pedir que se avise algo antes: VRChat)
            showAlert(3, warn.optString("title"), warn.optString("text"), I18n.t("Cancelar"), I18n.t("Abrir igualmente"), () -> open(gameId, true));
        }
        private void open(String gameId, boolean force) {
            lastGameId = gameId;
            nativeGameTiming(true);
            Link.I.send("{\"type\":\"launch\",\"game\":\"" + gameId + "\"" + (force ? ",\"force\":true" : "") + "}");
            closePanel(GAMES_ID);
            windowsAway();
        }
        @Override public void backToGame() { Link.I.send("{\"type\":\"rejoin\"}"); closePanel(GAMES_ID); }
        @Override public void quitGame() {
            alertOwner=panels.containsKey(CONTROL_ID)?CONTROL_ID:GAMES_ID;
            showAlert(3, I18n.t("¿Cerrar el juego?"), I18n.t("Lo que no guardaste se pierde."), I18n.t("Cancelar"), I18n.t("Cerrar"),
                    () -> Link.I.send("{\"type\":\"quitgame\"}"));
        }
        @Override public void connect(Link.Mac m) {
            OsLog.i("Conectar a " + m.name);
            prefs().edit().putString("lastMac", m.name).apply();
            Link.I.disconnect(); Link.I.connectTo(m); appKey = ""; refreshMacUi();
            watchConnect(m);
        }
        @Override public void disconnect() {
            macTapTime = 0;
            nativeMacTiming(false);
            OsLog.i("Desconectar / cancelar");
            connectAt = 0;
            if (pairMac != null) { pairMac = null; closePanel(DIALOG_ID); Link.I.cancelPairing(); } else Link.I.disconnect();
            appKey = ""; refreshMacUi();
        }
        @Override public void forget() {
            Link.Mac t = Link.I.target();
            if (t == null) return;
            alertOwner=panels.containsKey(CONTROL_ID)?CONTROL_ID:MAC_ID;
            showAlert(3, I18n.host("¿Olvidar esta Mac?"), I18n.t("La próxima vez vas a tener que poner el código de nuevo."), I18n.t("Cancelar"), I18n.t("Olvidar"), () -> {
                Link.I.forget(t.name);
                Link.I.disconnect();
                appKey = ""; refreshMacUi();
                OsLog.i("Mac olvidada: " + t.name);
            });
        }
        @Override public void showMacScreen() { VrActivity.this.showMacScreen(); }
        @Override public void setDeskQuality(int maxW, int fps) {
            prefs().edit().putInt("deskMaxW", maxW).putInt("deskFps", fps).apply();
            DeskUi.sendCfg(VrActivity.this);
            renderApp(SETTINGS_ID);
            OsLog.i("Calidad de la pantalla de la Mac: " + maxW + " px, " + fps + " fps");
        }
        @Override public void setDeskAudio(String where) {
            prefs().edit().putString("deskAudio", where).apply();
            DeskUi.sendCfg(VrActivity.this);
            refreshMacUi();
            OsLog.i("Sonido de la Mac: " + where);
        }
        @Override public void openMac() { closePanel(GAMES_ID); openControl(true); }
        @Override public void setRealHands(boolean on) { prefs().edit().putBoolean("realHands", on).apply(); nativeSetRealHands(on); renderApp(SETTINGS_ID); }
        @Override public void setEnvironment(int e) { pickEnvironment(e); }
        @Override public void setOpacity(float a) { WidgetKit.opacity = a; prefs().edit().putFloat("opacity", a).apply(); restyleAll(); }
        @Override public void addDisplay() {
            // un monitor virtual de la Mac, en su propia ventana (los monitores conectados de verdad no: en VRmin OS
            // se ponen en espejo con la pantalla principal mientras estás en el visor)
            if (!Link.I.isConnected()) { OsLog.i("Agregar pantalla: sin conexión con la Mac"); return; }
            if (panels.containsKey(WindowUi.MONITOR_ID)) { nativeResetPanel(WindowUi.MONITOR_ID); return; }   // (ya estaba: al frente)
            double ma = 0;
            int[] sz = monitorWindowSize(ma);
            Link.I.send("{\"type\":\"wsize\",\"id\":" + WindowUi.MONITOR_ID + ",\"w\":" + sz[0] + ",\"h\":" + sz[1] + ",\"shape\":" + (ma <= 0 ? 0 : ma < 3 ? 1 : 2) + "}");
            openWindow(WindowUi.MONITOR_ID, I18n.t("Monitor virtual"), "", sz[0], sz[1]);
            OsLog.i("Agregar pantalla: monitor virtual");
        }
        @Override public void setUltrawide(double aspect) {
            if(panels.containsKey(TV_ID) && Link.I.isConnected()) nativeStretchDisplay((float)aspect);
            prefs().edit().putFloat("ultrawide", (float) aspect).apply();   // (se vuelve a pedir cada vez que abrís la pantalla de la Mac)
            Link.I.send("{\"type\":\"ultrawide\",\"aspect\":" + String.format(java.util.Locale.US, "%.4f", aspect) + "}"); appKey = "";
        }
    };

    private void closePanel(int id) {
        if(id==CONTROL_ID) draggingControl=null;
        if (id == PERF_ID) {
            perfHeading=null;
            ui.removeCallbacks(perfTick);
            perfFps = perfData = null;
        }
        if(id==NOTIF_ID){
            ui.removeCallbacks(notifGone);
            ui.removeCallbacks(noticeFailed);
            openingNotice="";
        }
        if (id == Widgets.GROUP_ID) Widgets.visible(false,false);
        if (id == tipWinId && id != COACH_ID) { tipWinId = 0; tipWin = -1; closePanel(COACH_ID); }
        if (id == DIALOG_ID) { dialogKind = 0; dialogCancel = null; }
        if (id == BROWSER_ID && browser != null) { prefs().edit().putString("browserUrl", browser.url() == null ? "" : browser.url()).apply(); browser.destroy(); browser = null; }
        if(id==PLAYER_ID) ui.removeCallbacks(compactPoll);
        if(id==NOTES_ID && notesApp!=null){notesApp.dispose();notesApp=null;}
        if (id == BROWSER_ID) mediaChanged();
        if (id == PHOTOS_ID && photos != null) { photos.destroy(); photos = null; }
        if (id == MUSIC_ID && musicApp != null) { musicApp.dispose(); musicApp = null; }
        if (id == FILES_ID && filesApp != null) { filesApp.dispose(); filesApp = null; }
        if (id == SETTINGS_ID && settingsApp != null) { settingsApp.dispose(); settingsApp = null; }
        if (id == BROWSER_ID || id == NOTES_ID) { if (KeyboardUi.local != null) { KeyboardUi.local = null; closeKeyboard(); } }
        Panel p = panels.remove(id);
        if (p == null) return;
        release(p);
        nativeDestroyPanel(id);
    }

    /// Cerrar la pantalla de la Mac (deja de mandarse; «Ver pantalla» la vuelve a abrir)
    // ---------------------------------------------------------------- consejos (VRmin OS)
    private static final int TIP_ID = Widgets.BASE_ID + 0x88, COACH_ID = Widgets.BASE_ID + 0x89;
    private int tipIntro = -1, tipWin = -1, tipWinId = 0;
    private int[] tipSteps;

    /// La primera vez: las tarjetas de bienvenida, una por vez (Inicio, centro de control, todo delante, la perilla)
    private void introTipsMaybe() {
        if (prefs().getBoolean("tipsIntro", false) || tipIntro >= 0) return;
        if (loading.active() || awayAt > 0) { ui.postDelayed(this::introTipsMaybe, 3000); return; }   // (cargando o en un juego: después)
        tipIntro = 0;
        showIntroTip();
    }
    private void showIntroTip() {
        closePanel(TIP_ID);
        if (tipIntro >= Tips.INTRO.length) {
            prefs().edit().putBoolean("tipsIntro", true).apply();
            tipIntro = -1;
            if (panels.containsKey(TV_ID)) windowTipsMaybe(TV_ID);
            return;
        }
        Panel p = createPanel(TIP_ID, Tips.INTRO_W, Tips.INTRO_H, meters(Tips.INTRO_W, 1.0f), false);
        if (p == null) return;
        show(p, Tips.intro(p.pres.getContext(), tipIntro, () -> { tipIntro++; showIntroTip(); }));
    }

    /// La primera ventana de la Mac: globitos debajo de cada parte (la píldora, cerrar, los efectos, la esquina y el mouse)
    private void windowTipsMaybe(int winId) {
        // (VRmin OS: los de bienvenida primero —al terminar, siguen estos—: si no, esperando a que termine de cargar un
        //  espacio, se veían estos y los de bienvenida no aparecían nunca)
        if (!prefs().getBoolean("tipsIntro", false)) { introTipsMaybe(); return; }
        if (prefs().getBoolean("tipsWindow", false) || tipWin >= 0 || tipIntro >= 0 || !panels.containsKey(winId)) return;
        tipWinId = winId;
        tipSteps = new int[]{Tips.AT_PILL, Tips.AT_CLOSE, Tips.AT_FX, Tips.AT_CORNER, 4};
        tipWin = 0;
        showWindowTip();
    }
    private void showWindowTip() {
        closePanel(COACH_ID);
        if (tipWin < 0 || tipWin >= tipSteps.length || !panels.containsKey(tipWinId)) {
            prefs().edit().putBoolean("tipsWindow", true).apply();
            tipWin = -1; tipWinId = 0;
            return;
        }
        int at = tipSteps[tipWin];
        // (el alto, según su texto: con un texto largo, el botón quedaba afuera y no se podía cerrar)
        String step = (tipWin + 1) + " / " + tipSteps.length;
        android.view.View probe = Tips.bubble(this, at, step, () -> { }, () -> { });
        float den = getResources().getDisplayMetrics().density;
        probe.measure(android.view.View.MeasureSpec.makeMeasureSpec(Math.round(Tips.BUBBLE_W * den), android.view.View.MeasureSpec.EXACTLY),
                android.view.View.MeasureSpec.makeMeasureSpec(0, android.view.View.MeasureSpec.UNSPECIFIED));
        int h = Math.max(Tips.BUBBLE_H, (int) Math.ceil(probe.getMeasuredHeight() / den) + 6);
        Panel p = createPanel(COACH_ID, Tips.BUBBLE_W, h, meters(Tips.BUBBLE_W, 1.3f), false);
        if (p == null) return;
        nativeAttachPanel(COACH_ID, tipWinId);
        nativeSetDockAt(COACH_ID, at == 4 ? Tips.AT_PILL : at);
        show(p, Tips.bubble(p.pres.getContext(), at, step, () -> { tipWin++; showWindowTip(); },
                () -> { tipWin = tipSteps.length; showWindowTip(); }));   // (el tilde: se termina y no vuelve —showWindowTip lo anota—)
    }

    /// VRmin OS: las ventanas que sacaste de la Mac: se cierran con su pantalla (sin ella, el mouse casi no llega a ellas) y
    /// vuelven a la Mac
    private final java.util.Set<Integer> tornWins = new java.util.HashSet<>();

    private void closeTv() {
        closePanel(NOTIF_ID);
        nativeRememberStation(true);
        for (int id : new java.util.ArrayList<>(tornWins)) if (panels.containsKey(id)) closeWindow(id);
        tornWins.clear();
        if (tipWinId == TV_ID) { tipWinId = 0; tipWin = -1; closePanel(COACH_ID); }
        tvAspectNow = 0;
        nativeMouse(4, 0, 0);   // (el mouse de la Mac vuelve a la Mac: el Host lo suelta al apagarse la pantalla)
        Link.I.send("{\"type\":\"desk\",\"on\":false}");
        removeToolbars(TV_ID);
        closePanel(TV_ID);
    }


    /// Lo que pueden ver los widgets (cada uno solo las partes de sus permisos)
    private String widgetData() {
        org.json.JSONObject o = new org.json.JSONObject();
        try {
            if (widgetPermissions.contains("battery")) {
                int[] cb = nativeControllerBattery();   // (los controles: -1 si el Quest no la cuenta)
                o.put("battery", new org.json.JSONObject()
                        .put("reading",batteryReading==null?"":batteryReading).put("headset", headsetLevel)
                        .put("charging", headsetCharging)
                        .put("left", cb[0]).put("right", cb[1]));
            }
            if (widgetPermissions.contains("perf")) o.put("perf", new org.json.JSONObject(nativeWidgetStats())
                .put("limited",false).put("en",I18n.english()));
            if (!widgetPermissions.contains("mac")) return o.toString();
            Link.Mac m = Link.I.target();
            org.json.JSONObject st = Link.I.state();
            o.put("mac", new org.json.JSONObject()
                    .put("connected", st != null)
                    .put("name", m != null ? m.name : "")
                    .put("game", st != null ? st.optString("gameName", "") : ""));
        } catch (Exception e) { OsLog.fallo(e); }
        return o.toString();
    }

    // ------------------------------------------------------------------ indicador de rendimiento
    private Panel hud;
    private TextView hudText;
    private final Runnable hudTick = new Runnable() {
        @Override public void run() {
            if (hud == null) return;
            try {
                org.json.JSONObject o = new org.json.JSONObject(nativeStats());
                org.json.JSONObject st = Link.I.state();
                String game = st != null ? st.optString("gameName", "") : "", mac = st != null ? st.optString("macModel", "Mac") : "Mac";
                if (mac.isEmpty()) mac = "Mac";
                StringBuilder b = new StringBuilder();
                if (o.optBoolean("conectado") && o.optBoolean("enJuego"))
                    b.append(I18n.t("FPS ")).append(game.isEmpty() ? I18n.t("del juego") : game).append(" (").append(mac).append("): ").append(o.optInt("juego")).append(" fps\n");
                b.append(I18n.t("FPS visor (")).append(android.os.Build.MODEL).append("): ").append(o.optInt("pantalla", o.optInt("visor"))).append(" fps");
                int headsetHz=o.optInt("hz",0);
                if(headsetHz>0) b.append(" · ").append(headsetHz).append(" Hz");
                if (o.optBoolean("enJuego") && prefs().getBoolean("gameSgsr",false))
                    b.append(o.optBoolean("sgsrActive") ? " · SGSR" : (I18n.english()?" · SGSR idle":" · SGSR inactivo"));
                if (o.optBoolean("enJuego") && prefs().getBoolean("mixedHands",false) && o.optInt("mixedStatus")<0)
                    b.append(I18n.english()?" · Mixed tracking unavailable":" · Seguimiento mixto no disponible");
                if (o.optBoolean("generando")) b.append(I18n.t(" · con cuadros generados"));
                b.append(o.optBoolean("usb") ? I18n.t("\nCable USB  ") : I18n.t("\nWi-Fi  ")).append(String.format(java.util.Locale.US, "%.1f", o.optDouble("mbps"))).append(I18n.t(" Mbps"));
                // Tiempos de cada etapa en la Mac (para saber qué limita y cuánto margen queda)
                org.json.JSONObject pf = st != null ? st.optJSONObject("perf") : null;
                boolean congested = pf != null && pf.optInt("networkBusy") == 1;
                if (o.optBoolean("enJuego") && pf != null && pf.optInt("targetKbps") > 0) {
                    b.append(I18n.english() ? " · Target " : " · Objetivo ")
                     .append(String.format(java.util.Locale.US, "%.1f Mbps", pf.optInt("targetKbps") / 1000.0));
                    if (congested || pf.optInt("networkSkips") > 0)
                        b.append(I18n.english() ? " · Peak queue " : " · Cola máx. ").append(pf.optInt("queueKiB")).append(" KiB")
                         .append(I18n.english() ? " · Skipped " : " · Omitidos ").append(pf.optInt("networkSkips"));
                }
                if (o.optBoolean("enJuego") && pf != null && "windows".equals(pf.optString("backend"))) {
                    b.append(String.format(java.util.Locale.US,
                            I18n.english() ? "\nPC · %s · %s · %d in → %d encoded fps · Video %.1f ms\nQueue %d ms · Send %d ms"
                                           : "\nPC · %s · %s · %d fps de entrada → %d codificados · Video %.1f ms\nCola %d ms · Envío %d ms",
                            pf.optString("transfer"), pf.optString("encoder"), pf.optInt("inputFps"), pf.optInt("encoderFps"),
                            pf.optDouble("video", 0), pf.optInt("queueMs"), pf.optInt("sendMs")));
                } else if (o.optBoolean("enJuego") && pf != null && pf.has("hz")) {
                    int hz = Math.max(1, pf.optInt("hz", 90));
                    double budget = 1000.0 / hz, wait = pf.optDouble("espera"), gms = pf.optDouble("juego"), copy = pf.optDouble("copia"),
                            macMs = pf.optDouble("mac"), video = pf.optDouble("video"), gpu = pf.optDouble("gpu", 0);
                    int fps = pf.optInt("fps"), got = pf.optInt("recibidos"), skip = pf.optInt("saltados");
                    b.append(String.format(java.util.Locale.US, I18n.t("\nMac: juego %.1f ms · copia %.1f ms (espera GPU %.1f) · video %.1f ms (de %.1f ms por cuadro)"),
                            gms, copy + macMs, gpu, video, budget));
                    int margin = (int) Math.round(Math.max(0, Math.min(100, wait / budget * 100)));
                    String limit;
                    if (congested) limit = I18n.english() ? "network send queue" : "la cola de envío de la Mac";
                    else if (skip > 2) limit = I18n.t("el video (bajá Mbps o nitidez)");
                    else if (fps < hz * 0.93 && wait < 0.5) limit = I18n.t("el juego (la Mac no llega: bajá nitidez o Hz)");
                    else if (got < fps * 0.9) limit = I18n.t("la copia de la imagen");
                    else limit = I18n.t("nada: hay margen para subir la calidad");
                    b.append(String.format(java.util.Locale.US, I18n.t("\nMargen %d%%  ·  limita: %s"), margin, limit));
                    if (pf.has("backend")) {
                        String motor = "windows".equals(pf.optString("backend")) ? "Windows" : "gptk3".equals(pf.optString("backend")) ? "D3DMetal (GPTK 3)" : "DXMT";
                        b.append(String.format(java.util.Locale.US, I18n.t("\nMotor: %s  ·  %s  ·  %s  ·  %d Mbps  ·  codificador %d fps"),
                                motor, pf.optString("resolution"), pf.optString("codec"), pf.optInt("bitrate"), pf.optInt("encoderFps")));
                    }
                }
                if (!o.optBoolean("conectado")) b.append(I18n.host("\nSin conexión con la Mac"));
                else if (o.optBoolean("enJuego")) b.append("\n").append(I18n.t("Demora  ")).append(o.optInt("lat")).append(I18n.t(" ms   ·   perdidos  ")).append(o.optInt("perdidos"));
                else b.append(I18n.t("\nEscritorio y ventanas  ")).append(o.optInt("escritorio")).append(I18n.t(" fps"));
                if(!o.optBoolean("enJuego") && o.optInt("fondo")>0) {
                    b.append(I18n.english()?" · Background ":" · Fondo ").append(o.optInt("fondo")).append("%");
                    if(o.optBoolean("lectura")) b.append(I18n.english()?" · Reading":" · Lectura");
                }
                if(batteryReading!=null) {
                    b.append("\n").append(batteryReading);
                }
                if(!android.text.TextUtils.equals(hudText.getText(),b)) hudText.setText(b);
            } catch (Exception e) { OsLog.fallo(e); }
            ui.postDelayed(this, 1000);
        }
    };

    @Override public void setHud(boolean wanted) {
        final boolean on = wanted && inGameNow;   // (queda elegido para todos los juegos, hasta que lo apagues: «hud»)
        if (on == (hud != null)) return;

        if (on) {
            hud = createPanel(HUD_ID, 960, 405, 0.86f, false);   // (más alto: con los tiempos de la Mac)
            if (hud == null) return;
            prefs().edit().putBoolean("performanceHud",true).apply();
            nativeSetHud(HUD_ID);
            nativeSetPanelInGame(HUD_ID, true);
            Context c = hud.pres.getContext();
            android.widget.FrameLayout root = new android.widget.FrameLayout(c);
            root.setBackgroundColor(Color.TRANSPARENT);
            hudText = Ui.label(c, I18n.t("Midiendo…"), 16, Ui.TEXT, true);
            // Fit queue details and long game names inside the existing layer.
            hudText.setMaxWidth(960);
            hudText.setMaxHeight(285);
            hudText.setAutoSizeTextTypeUniformWithConfiguration(18, 24, 1, android.util.TypedValue.COMPLEX_UNIT_PX);
            hudText.setLineSpacing(0, 1.1f);
            hudText.setPadding(Ui.dp(c, 24), Ui.dp(c, 15), Ui.dp(c, 24), Ui.dp(c, 15));
            hudText.setBackground(Ui.glass(c, 27, 200));
            root.addView(hudText, new android.widget.FrameLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT, android.view.Gravity.TOP | android.view.Gravity.CENTER_HORIZONTAL));
            hud.pres.getWindow().setBackgroundDrawable(new ColorDrawable(Color.TRANSPARENT));
            show(hud, root);
            nativeStats();  // Reiniciar el intervalo al mostrar el indicador.
            ui.postDelayed(hudTick,1000);
        } else {
            prefs().edit().putBoolean("performanceHud",false).apply();
            ui.removeCallbacks(hudTick);
            panels.remove(HUD_ID);
            release(hud);
            nativeDestroyPanel(HUD_ID);
            hud = null; hudText = null;
        }
        for (Panel p : panels.values()) if (p.hudPaint != null) p.hudPaint.run();
    }

    // ------------------------------------------------------------------ barra de botones
    /// La barra cierra sola su panel (3D o tamaño) unos segundos después de que dejás de usarlo
    private static final class BarRoot extends android.widget.FrameLayout {
        Runnable onUse;
        long lastPress=-2000;
        BarRoot(Context c) { super(c); }
        @Override public boolean dispatchTouchEvent(MotionEvent e) { lastPress=SystemClock.uptimeMillis(); if (onUse != null) onUse.run(); return super.dispatchTouchEvent(e); }
        @Override public boolean dispatchGenericMotionEvent(MotionEvent e) { if (onUse != null) onUse.run(); return super.dispatchGenericMotionEvent(e); }
    }

    private Runnable tv3dPaint;   // repinta el botón 3D de la pantalla principal si algo cambia desde el menú

    /// Barra de botones por fuera de la ventana (arriba a la izquierda), al estilo de visionOS:
    /// menú (pantalla principal), 3D, tamaño, curvar, rendimiento (pantalla principal), traer adelante y cerrar.
    /// Arriba de la barra (transparente) aparece el panel del 3D o del tamaño:
    ///  · tocar 3D o tamaño lo abre (o cierra);
    ///  · mantenerlos apretados y mover el control a los costados ajusta directo, y al soltar se cierra.
    /// Una barra de botones (panel aparte): fila de botones y, del otro lado, el lugar de los paneles (3D, tamaño) y los avisos
    private final class Bar {
        Panel t;
        BarRoot root;
        android.widget.FrameLayout pop;
        android.widget.LinearLayout row;
        TextView flash;
        java.util.function.Consumer<String> say, tip;
        Runnable closePop;
        Context c;
        /// below: la barra va debajo de la pantalla (los paneles se abren hacia abajo, a la derecha)
        Bar(int tid, int parentId, int nb, boolean below) {
            final int popH = 128;
            int dpW = nb * 50 + 12, dpH = 58 + 10 + popH;
            t = createPanel(tid, dpW, dpH, 0.40f * dpW / 302f, false);
            if (t == null) return;
            nativeAttachPanel(tid, parentId);
            nativeSetDock(tid, below ? 1 : 0);
            c = t.pres.getContext();
            row = new android.widget.LinearLayout(c);
            row.setOrientation(android.widget.LinearLayout.HORIZONTAL);
            row.setGravity(android.view.Gravity.CENTER_VERTICAL);
            int pad = Ui.dp(c, 6);
            row.setPadding(pad, pad, pad, pad);
            row.setBackground(Ui.glass(c, 999, 225));
            root = new BarRoot(c);
            root.setBackgroundColor(Color.TRANSPARENT);
            pop = new android.widget.FrameLayout(c);
            pop.setVisibility(View.INVISIBLE);
            int side = below ? android.view.Gravity.END : android.view.Gravity.START;
            root.addView(pop, new android.widget.FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, Ui.dp(c, popH), below ? android.view.Gravity.BOTTOM : android.view.Gravity.TOP));
            root.addView(row, new android.widget.FrameLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, Ui.dp(c, 58), (below ? android.view.Gravity.TOP : android.view.Gravity.BOTTOM) | side));
            closePop = () -> pop.setVisibility(View.INVISIBLE);
            flash = Ui.label(c, "", 17, Ui.TEXT, true);
            flash.setMaxLines(3);
            flash.setEllipsize(android.text.TextUtils.TruncateAt.END);
            flash.setPadding(Ui.dp(c, 18), Ui.dp(c, 10), Ui.dp(c, 18), Ui.dp(c, 10));
            flash.setBackground(Ui.glass(c, 999, 235));
            Ui.leadingIcon(flash, "dot", 16, Ui.ACCENT);
            flash.setCompoundDrawablePadding(Ui.dp(c, 6));
            flash.setVisibility(View.GONE);
            pop.addView(flash, new android.widget.FrameLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT,
                    (below ? android.view.Gravity.TOP : android.view.Gravity.BOTTOM) | side));
            final Runnable hideFlash = () -> { if (flash.getVisibility() == View.VISIBLE) pop.setVisibility(View.INVISIBLE); };
            say = msg -> {
                for (int i = 0; i < pop.getChildCount(); i++) pop.getChildAt(i).setVisibility(View.GONE);
                flash.setText(msg);
                flash.setVisibility(View.VISIBLE);
                pop.setVisibility(View.VISIBLE);
                root.removeCallbacks(hideFlash);
                root.postDelayed(hideFlash, 1800);
            };
            // (el nombre del botón no tapa un panel abierto, como el del tamaño o el 3D)
            tip = name -> {
                boolean other = pop.getVisibility() == View.VISIBLE && flash.getVisibility() != View.VISIBLE;
                if (!other && SystemClock.uptimeMillis()-root.lastPress>=1800) say.accept(name);
            };
            root.onUse = () -> { root.removeCallbacks(closePop); if (pop.getVisibility() == View.VISIBLE) root.postDelayed(closePop, 6000); };
        }
        /// Un botón con ícono; apuntándole un segundo aparece su nombre
        void divider() {
            View line=new View(c);
            line.setBackgroundColor(WidgetKit.ring());
            android.widget.LinearLayout.LayoutParams lp=new android.widget.LinearLayout.LayoutParams(Ui.dp(c,1),Ui.dp(c,24));
            lp.leftMargin=Ui.dp(c,5);lp.rightMargin=Ui.dp(c,9);
            row.addView(line,lp);
        }
        TextView btn(String icon, Runnable action) {
            TextView b = Ui.circle(c, "");
            Icons.on(b, icon, icon.equals("menu") ? 30 : 22);   // (el del menú, más grande)
            b.setBackground(Ui.hoverable(c, Color.argb(30, 255, 255, 255), 23, false));
            if (action != null) b.setOnClickListener(v -> action.run());
            final String name = toolName(icon);
            if(name!=null) b.setContentDescription(name);
            Ui.ToolLight light=new Ui.ToolLight(c);
            android.content.SharedPreferences settings=prefs();
            final Runnable show = () -> { if (name != null) tip.accept(name); };
            b.setOnHoverListener((v, e) -> {
                light.update(v,e,settings.getBoolean("quietMotion",false));
                if (e.getAction() == MotionEvent.ACTION_HOVER_ENTER) v.postDelayed(show, 1000);
                else if (e.getAction() == MotionEvent.ACTION_HOVER_EXIT) v.removeCallbacks(show);
                return false;
            });
            android.widget.LinearLayout.LayoutParams lp = new android.widget.LinearLayout.LayoutParams(Ui.dp(c, 46), Ui.dp(c, 46));
            lp.rightMargin = Ui.dp(c, 4);
            row.addView(b, lp);
            return b;
        }
        void show() {
            t.pres.getWindow().setBackgroundDrawable(new ColorDrawable(Color.TRANSPARENT));
            VrActivity.this.show(t, root);
        }
    }

    /// Las dos barras de una pantalla: se quitan juntas
    private final Map<Integer, Integer> toolbars2 = new HashMap<>();   // ventana -> su barra de abajo
    private void removeToolbars(int id) {
        for (Map<Integer, Integer> m : java.util.Arrays.asList(toolbars, toolbars2)) {
            Integer old = m.remove(id);
            if (old != null) { Panel ob = panels.remove(old); if (ob != null) release(ob); nativeDestroyPanel(old); }
        }
    }
    /// El láser no toca estas pantallas (se apuntan igual sus botones). Al abrir la app, todas se tocan.
    private final java.util.Set<Integer> noTouch = new java.util.HashSet<>();

    /// Botones de cada pantalla, en dos barras por fuera de ella:
    ///  · arriba: teclado, vista y cine.
    ///  · abajo: imagen y monitores.
    /// Los paneles del 3D y del tamaño se abren al lado de su barra: tocar abre o cierra; mantener y mover ajusta directo.
    private void createToolbar(int id, Panel owner) {
        final boolean tv = id == TV_ID;
        removeToolbars(id);   // nunca dos barras para la misma pantalla
        // La pantalla principal en un ambiente con pantalla fija (living, cine) no cambia de tamaño, ni se curva, ni se mueve.

        int tidTop = nextToolbarId++, tidBot = nextToolbarId++;   // (positivos: la parte nativa usa -1 como "ninguno")
        Bar top = new Bar(tidTop, id, 7, false);
        if (top.t == null) return;
        toolbars.put(id, tidTop);
        Bar bot = new Bar(tidBot, id, 8, true);
        if (bot.t == null) { removeToolbars(id); return; }
        toolbars2.put(id, tidBot);

        // ---- arriba: la ventana
        // (VRmin OS: sin el botón del menú, ni el del láser, ni el de pausar: nada que te deje sin láser)
        top.btn("keyboard", () -> { toggleKeyboardFor(id); top.say.accept(panels.containsKey(KEYBOARD_ID) ? I18n.t("Teclado abierto") : I18n.t("Teclado cerrado")); });
        if(tv) {
            TextView eye=top.btn("eye",()->{
                top.closePop.run();
                if(fxOwner==id && fxPage==FX_KEYS) closeFxMenu();
                else openFxMenu(id,FX_KEYS);
            });
            eye.setContentDescription(keyboardTitle());
        }
        nativeSetPanelNoTouch(id, false);
        // Fijar a la vista: la ventana te sigue suavemente cuando girás la cabeza
        final TextView[] bf = new TextView[1];
        final Runnable paintFollow = () -> {
            boolean on = following.contains(id);
            bf[0].setBackground(Ui.hoverable(top.c, on ? Ui.ACCENT : Color.argb(30, 255, 255, 255), 23, false));
            bf[0].setSelected(on);
            bf[0].setForeground(Icons.of(top.c, on ? "lock" : "unlock", 22, on ? Ui.ACCENT_DARK : Ui.TEXT));
        };
        top.divider();
        bf[0] = top.btn("unlock", () -> {
            boolean on = !following.contains(id);
            if (on) following.add(id); else following.remove(id);
            nativeSetFollow(id, on);
            paintFollow.run();
            top.say.accept(on ? I18n.t("Fijada a tu vista: te sigue cuando girás") : I18n.t("Suelta: se queda en su lugar"));
        });
        paintFollow.run();
        // (VRmin OS: cerrar y centrar van por el punto nativo y la barra de agarre)

        // ---- abajo: la imagen
        Context c = bot.c;
        android.widget.FrameLayout pop = bot.pop;
        BarRoot root = bot.root;
        // panel del 3D: modo + intensidad
        android.widget.LinearLayout p3 = popBox(c);
        android.widget.LinearLayout chips = new android.widget.LinearLayout(c);
        chips.setOrientation(android.widget.LinearLayout.HORIZONTAL);
        String[] modes = {I18n.t("Apagado"), I18n.t("IA"), "SBS", I18n.t("Arriba/abajo")};
        TextView[] chip = new TextView[4];
        android.widget.SeekBar str = seek(c);
        TextView strLabel = Ui.label(c, "", 14, Ui.TEXT, true);
        Runnable[] paint3D = new Runnable[1];
        for (int i = 0; i < 4; i++) {
            final int m = i;
            chip[i] = Ui.pill(c, modes[i]);
            chip[i].setTextSize(14);
            chip[i].setPadding(Ui.dp(c, 8), Ui.dp(c, 6), Ui.dp(c, 8), Ui.dp(c, 6));
            chip[i].setOnClickListener(v -> { setMode3D(id, owner, m); paint3D[0].run(); });
            android.widget.LinearLayout.LayoutParams lp = new android.widget.LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
            lp.rightMargin = Ui.dp(c, 4);
            chips.addView(chip[i], lp);
        }
        p3.addView(chips);
        View strRowV = seekRow(c, strLabel, str);
        p3.addView(strRowV);
        str.setOnSeekBarChangeListener(seekListener(p -> { setStrength3D(id, owner, p); paint3D[0].run(); }));
        // Ampliar (SBS y arriba/abajo): las barras negras del video se sacan solas; esto lo agranda (se pasa de los bordes)
        android.widget.SeekBar zm = seek(c);
        TextView zmLabel = Ui.label(c, "", 14, Ui.TEXT, true);
        View zmRowV = seekRow(c, zmLabel, zm);
        p3.addView(zmRowV);
        zm.setOnSeekBarChangeListener(seekListener(p -> { owner.zoomP = p; nativeSetZoom(id, 1f + 3f * p / 100f); paint3D[0].run(); }));
        pop.addView(p3, new android.widget.FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT, android.view.Gravity.TOP));
        // paneles de tamaño y curva: control en %, de a poco (arrastrar es relativo y suave; − / + de a un paso)
        Object[] cv = stepPanel(c, pop, I18n.t("Curva"), () -> owner.curveP, v -> setCurve(id, owner, v), 2, 30f);
        for (Object[] o : new Object[][]{cv}) {   // (se abren hacia abajo, pegados a la barra)
            View v = (View) o[0];
            if (v.getLayoutParams() instanceof android.widget.FrameLayout.LayoutParams) ((android.widget.FrameLayout.LayoutParams) v.getLayoutParams()).gravity = android.view.Gravity.TOP;
        }
        TextView b3 = bot.btn("cube", null);
        paint3D[0] = () -> {
            int mode = mode3D(id, owner);
            // prendido: el botón se llena de ámbar y el ícono pasa a oscuro
            b3.setSelected(mode>0);
            b3.setForeground(Icons.of(c, "cube", 22, mode > 0 ? Ui.ACCENT_DARK : Ui.TEXT));
            b3.setBackground(Ui.hoverable(c, mode > 0 ? Ui.ACCENT : Color.argb(30, 255, 255, 255), 23, false));
            for (int i = 0; i < 4; i++) {
                chip[i].setSelected(i==mode);
                chip[i].setBackground(Ui.hoverable(c, i == mode ? Ui.ACCENT_SEG : 0, 999, false));
                chip[i].setTextColor(i == mode ? Ui.ACCENT_TEXT : Ui.TEXT2);
            }
            int sv = strength3D(id, owner);
            if (str.getProgress() != sv) str.setProgress(sv);
            // la intensidad es solo para la IA: en SBS y arriba/abajo (3D real) no aparece, para no confundir
            strRowV.setVisibility(mode == 1 ? View.VISIBLE : View.GONE);
            strLabel.setText(I18n.t("Intensidad  ") + sv + "%");
            zmRowV.setVisibility(mode >= 2 ? View.VISIBLE : View.GONE);
            if (zm.getProgress() != owner.zoomP) zm.setProgress(owner.zoomP);
            zmLabel.setText(I18n.t("Ampliar  ×") + String.format(java.util.Locale.US, "%.1f", 1f + 3f * owner.zoomP / 100f));
        };
        paint3D[0].run();
        if (tv) tv3dPaint = paint3D[0];
        holdButton(b3, root, pop, p3, null, str, 0f,
                () -> { if (mode3D(id, owner) == 0) setMode3D(id, owner, 1); },   // mantener = intensidad de la IA (apagado → IA)
                p -> { if (mode3D(id, owner) == 1) setStrength3D(id, owner, p); }, paint3D[0], null);
        // Tamaño y curva (en la pantalla principal de un ambiente fijo, en gris)
        // (VRmin OS: el tamaño se cambia con las esquinas)
        TextView bc = bot.btn("curve", null);
        holdButton(bc, root, pop, (View) cv[0], null, (android.widget.SeekBar) cv[1], 30f, null, v -> setCurve(id, owner, v), (Runnable) cv[2], tv?bot:null);
        // Cambiar de monitor (pantalla principal y ventanas de pantalla): principal → otros monitores → monitor virtual (si
        // está abierto) → principal. Apuntándole un segundo dice a cuál cambiaría.
        final boolean isDisp = tv || ((id & 0x40000000) != 0 && id != WindowUi.MONITOR_ID);
        bot.divider();
        if (isDisp) {
            TextView bm = bot.btn("swapDisplay", null);
            bm.setOnClickListener(v -> { String[] n = nextDisplay(id, tv); if (n == null) { bot.say.accept(I18n.t("No hay otro monitor")); return; } switchDisplay(id, tv, Integer.parseInt(n[0])); bot.say.accept(I18n.t("Ahora: ") + n[1]); });
            final Runnable showNext = () -> { String[] n = nextDisplay(id, tv); bot.tip.accept(n == null ? I18n.t("No hay otro monitor") : I18n.t("Cambiar a: ") + n[1]); };
            Ui.ToolLight switchLight=new Ui.ToolLight(c);
            bm.setOnHoverListener((v, e) -> {
                switchLight.update(v,e,prefs().getBoolean("quietMotion",false));
                if (e.getAction() == MotionEvent.ACTION_HOVER_ENTER) v.postDelayed(showNext, 700);
                else if (e.getAction() == MotionEvent.ACTION_HOVER_EXIT) v.removeCallbacks(showNext);
                return false;
            });
        }
        if(tv) {
            android.widget.LinearLayout widths=popBox(c);
            pop.addView(widths,new android.widget.FrameLayout.LayoutParams(-1,-2,android.view.Gravity.TOP));
            bot.btn("display",()->{
                if(pop.getVisibility()==View.VISIBLE && widths.getVisibility()==View.VISIBLE){bot.closePop.run();return;}
                for(int i=0;i<pop.getChildCount();i++) pop.getChildAt(i).setVisibility(View.GONE);
                widths.removeAllViews();
                widths.addView(OsScreens.text(c,I18n.english()?"Display width":"Ancho de pantalla",16,true));
                widths.addView(widthChoices(c,bot.closePop));
                widths.setVisibility(View.VISIBLE);
                pop.setVisibility(View.VISIBLE);
                revealTools(widths,true);
                root.onUse.run();
            });
        }
        bot.btn("addDisplay", () -> { MenuUi m = mainMenu(); if (m != null) bot.say.accept(m.addMonitorFromBar()); });
        if(tv) {
            top.btn("cinema",()->{
                if(env==Panos.ROOM) {
                    top.say.accept(I18n.english()?"Choose a virtual space":"Elegí un espacio virtual");
                    return;
                }
                boolean on=nativeToggleCinema();
                OsLog.i(on ? "Cine: sí" : "Cine: no");
                top.say.accept(I18n.english()?(on?"Cinema on":"Cinema off"):(on?"Modo cine activado":"Modo cine desactivado"));
            });
        }
        top.show();
        bot.show();
    }

    private void revealTools(View box,boolean below) {
        box.animate().cancel();
        boolean quiet=prefs().getBoolean("quietMotion",false);
        box.setAlpha(quiet?1f:.45f);
        box.setTranslationY(quiet?0:Ui.dp(box.getContext(),6)*(below?-1:1));
        if(!quiet) box.animate().alpha(1f).translationY(0).setDuration(145).start();
    }

    /// Pantalla que se ve ahora en cada ventana de pantalla (cuando se cambió con el botón): ventana → pantalla
    private final java.util.Map<Integer, Integer> dispShown = new java.util.HashMap<>();
    /// Las pantallas de la Mac en orden: principal, otros monitores, monitor virtual (si está abierto). {id, nombre}
    private java.util.List<String[]> displayCycle() {
        java.util.List<String[]> out = new java.util.ArrayList<>();
        org.json.JSONObject st = Link.I.state();
        if (st == null) return out;
        org.json.JSONObject md = st.optJSONObject("mainDisplay");
        if (md != null) out.add(new String[]{String.valueOf(md.optLong("id")), I18n.t("Pantalla principal")});
        org.json.JSONArray ds = st.optJSONArray("displays");
        for (int i = 0; ds != null && i < ds.length(); i++) { org.json.JSONObject d = ds.optJSONObject(i); out.add(new String[]{String.valueOf(d.optLong("id")), d.optString("name", I18n.t("Monitor"))}); }
        long mon = st.optLong("monitorId", 0);
        if (mon != 0) out.add(new String[]{String.valueOf(mon), I18n.t("Monitor virtual")});
        return out;
    }
    /// A cuál cambiaría esa pantalla (null si no hay otra)
    private String[] nextDisplay(int id, boolean tv) {
        java.util.List<String[]> l = displayCycle();
        if (l.size() < 2) return null;
        org.json.JSONObject st = Link.I.state();
        long cur = tv ? (st != null ? st.optLong("deskDisplay", 0) : 0) : dispShown.getOrDefault(id, id) & 0xFFFFFFFFL;
        int at = -1;
        for (int i = 0; i < l.size(); i++) if (Long.parseLong(l.get(i)[0]) == cur) at = i;
        return l.get((at + 1) % l.size());
    }
    private void switchDisplay(int id, boolean tv, int to) {
        if (tv) Link.I.send("{\"type\":\"deskdisp\",\"id\":" + (to & 0xFFFFFFFFL) + "}");
        else { dispShown.put(id, to); Link.I.send("{\"type\":\"dispswap\",\"id\":" + (id & 0xFFFFFFFFL) + ",\"to\":" + (to & 0xFFFFFFFFL) + "}"); }
    }

    /// Nombre de lo que hace cada botón de la barra de una pantalla
    private static String toolName(String icon) {
        switch (icon) {
            case "menu": return I18n.t("Menú");
            case "cube": return I18n.t("3D");
            case "size": return I18n.t("Tamaño");
            case "curve": return I18n.t("Curvar");
            case "filter": return I18n.t("Filtro de imagen");
            case "addDisplay": return I18n.t("Agregar monitor");
            case "stats": return I18n.t("Indicador de rendimiento");
            case "unlock": case "lock": return I18n.t("Fijar a tu vista");
            case "cinema": return I18n.english()?"Cinema mode":"Modo cine";
            case "music": return I18n.english()?"Now playing":"Reproducción";
            case "eye": return keyboardTitle();
            case "keyboard": return I18n.t("Teclado");
            case "laser": return I18n.t("El láser toca la pantalla");
            case "pause": return I18n.t("Pausar controles y manos");
            case "sliders": return I18n.t("Ajustes de pantallas");
            case "swapDisplay": return I18n.t("Cambiar de monitor");
            case "display": return I18n.t("Ultrawide");
            case "recenter": return I18n.t("Traer adelante");
            case "close": return I18n.t("Cerrar");
            default: return null;
        }
    }

    /// Botón que abre su panel al tocarlo, o ajusta directo mientras se mantiene apretado (y al soltar se cierra)
    private void holdButton(TextView b, BarRoot root, android.widget.FrameLayout pop, View mine, View other,
                            android.widget.SeekBar rail, float gain, Runnable onHold, java.util.function.IntConsumer drag, Runnable paint, Bar curveGuard) {
        final float[] down = new float[1];
        final int[] start = new int[1];
        final boolean[] holding = {false}, moved = {false}, wasOpen = {false};
        final Runnable startHold = () -> {
            holding[0] = true;
            if (onHold != null) onHold.run();
            for (int i = 0; i < pop.getChildCount(); i++) pop.getChildAt(i).setVisibility(View.GONE);
            mine.setVisibility(View.VISIBLE);
            pop.setVisibility(View.VISIBLE);
            paint.run();
        };
        b.setOnTouchListener((v, e) -> {
            switch (e.getActionMasked()) {
                case MotionEvent.ACTION_DOWN:
                    if(curveGuard!=null && screenFixedNow()) {
                        curveGuard.say.accept(I18n.t("Esta pantalla no se puede curvar"));
                        return false;
                    }
                    holding[0] = false; moved[0] = false; down[0] = e.getX(); start[0] = -1;
                    wasOpen[0] = pop.getVisibility() == View.VISIBLE && mine.getVisibility() == View.VISIBLE;
                    v.setPressed(true);
                    v.postDelayed(startHold, 350);
                    return true;
                case MotionEvent.ACTION_MOVE:
                    if (!holding[0]) return true;
                    if (!moved[0] && Math.abs(e.getX() - down[0]) < Ui.dp(v.getContext(), 8)) return true;
                    moved[0] = true;
                    // posición del control sobre el riel del panel (el ancho de la barra hace de riel)
                    int[] bl = new int[2], sl = new int[2];
                    if (gain > 0) {
                        // de a poco: todo el ancho del riel = «gain» % (no salta)
                        if (start[0] < 0) start[0] = rail.getProgress();
                        int p = Math.round(start[0] + (e.getX() - down[0]) / Math.max(1, rail.getWidth()) * gain);
                        drag.accept(Math.max(0, Math.min(100, p)));
                    } else {
                        v.getLocationInWindow(bl); rail.getLocationInWindow(sl);
                        float x = bl[0] + e.getX() - sl[0];
                        drag.accept(Math.round(Math.max(0f, Math.min(1f, x / Math.max(1, rail.getWidth()))) * 100));
                    }
                    paint.run();
                    return true;
                case MotionEvent.ACTION_UP:
                case MotionEvent.ACTION_CANCEL:
                    v.removeCallbacks(startHold);
                    v.setPressed(false);
                    if (holding[0]) { if (!wasOpen[0]) pop.setVisibility(View.INVISIBLE); }
                    else if (e.getActionMasked() == MotionEvent.ACTION_UP) {
                        // tocar: abrir o cerrar su panel
                        if (wasOpen[0]) pop.setVisibility(View.INVISIBLE);
                        else {
                            for (int i = 0; i < pop.getChildCount(); i++) pop.getChildAt(i).setVisibility(View.GONE);
                            mine.setVisibility(View.VISIBLE); pop.setVisibility(View.VISIBLE); paint.run(); revealTools(mine,true);
                        }
                    }
                    holding[0] = false;
                    root.onUse.run();
                    return true;
            }
            return false;
        });
    }

    private static android.widget.LinearLayout popBox(Context c) {
        android.widget.LinearLayout l = new android.widget.LinearLayout(c);
        l.setOrientation(android.widget.LinearLayout.VERTICAL);
        l.setPadding(Ui.dp(c, 14), Ui.dp(c, 10), Ui.dp(c, 14), Ui.dp(c, 8));
        l.setBackground(Ui.glass(c, 26, 235));
        l.setVisibility(View.GONE);
        return l;
    }

    private static android.widget.SeekBar seek(Context c) {
        android.widget.SeekBar sb = new Ui.Slider(c);
        sb.setMax(100);
        Ui.tint(sb);
        return sb;
    }

    private static View seekRow(Context c, TextView label, android.widget.SeekBar sb) {
        android.widget.LinearLayout r = new android.widget.LinearLayout(c);
        r.setOrientation(android.widget.LinearLayout.HORIZONTAL);
        r.setGravity(android.view.Gravity.CENTER_VERTICAL);
        r.setPadding(0, Ui.dp(c, 6), 0, 0);
        r.addView(label, new android.widget.LinearLayout.LayoutParams(Ui.dp(c, 150), ViewGroup.LayoutParams.WRAP_CONTENT));
        r.addView(sb, new android.widget.LinearLayout.LayoutParams(0, Ui.dp(c, 40), 1f));
        return r;
    }

    private static android.widget.SeekBar.OnSeekBarChangeListener seekListener(java.util.function.IntConsumer onUser) {
        return new android.widget.SeekBar.OnSeekBarChangeListener() {
            @Override public void onProgressChanged(android.widget.SeekBar b, int p, boolean user) { if (user) onUser.accept(p); }
            @Override public void onStartTrackingTouch(android.widget.SeekBar b) { }
            @Override public void onStopTrackingTouch(android.widget.SeekBar b) { }
        };
    }

    // ------------------------------------------------------------------ 3D y tamaño de cada ventana
    private android.content.SharedPreferences prefs() { return getSharedPreferences("qvb", Context.MODE_PRIVATE); }

    private int mode3D(int id, Panel p) {
        if (id == TV_ID) return p.menu != null ? p.menu.mode3D() : prefs().getInt("3dMode", 0);
        return p.d3Mode;
    }

    private int strength3D(int id, Panel p) {
        int def = prefs().getInt("3dStrength", 30);
        return id == TV_ID || p.d3Str < 0 ? def : p.d3Str;
    }

    private void setMode3D(int id, Panel p, int mode) {
        if (id == TV_ID && p.menu != null) { p.menu.set3DModeFromBar(mode); return; }
        if (id == TV_ID) {   // VRmin OS (sin el menú de VRmin): lo mismo que hacía él
            prefs().edit().putInt("3dMode", mode).putBoolean("3d", mode > 0).apply();
            Link.I.send("{\"type\":\"depth3d\",\"on\":" + (mode == 1) + "}");   // (solo la IA necesita que la Mac calcule la profundidad)
            nativeSet3DMode(mode);
            return;
        }
        p.d3Mode = mode;
        if (p.win != null) p.win.set3D(mode == 1);   // solo la IA necesita que la Mac calcule la profundidad
        nativeSetPanel3D(id, mode, strength3D(id, p) / 100f * MAX_3D);
    }

    private void setStrength3D(int id, Panel p, int s) {
        if (id == TV_ID && p.menu != null) { p.menu.set3DStrengthFromBar(s); return; }
        if (id == TV_ID) { prefs().edit().putInt("3dStrength", s).apply(); nativeSet3DStrength(s / 100f * MAX_3D); return; }
        p.d3Str = s;
        nativeSetPanel3D(id, p.d3Mode, s / 100f * MAX_3D);
    }

    /// Tamaño en %: 0% = ×0,5 · 25% = tamaño original · 100% = ×2,5 (parejo en todo el recorrido)

    private boolean screenFixedNow() {
        return env==0 || env==2;
    }

    private void setCurve(int id, Panel p, int pos) {
        if(id==TV_ID && screenFixedNow()) return;
        pos = Math.max(0, Math.min(100, pos));
        p.curveP = pos;
        nativeSetCurve(id, pos / 100f);
    }

    /// VRmin OS: registro de la batería, cada 30 s en el registro de la Mac: el %, cuánta corriente se está gastando, la
    /// temperatura y qué estaba prendido (así se ve qué gasta más)
    private long lastDeskFrames = -1, lastDeskMs;
    private boolean xrExtsLogged = false;
    private final Runnable powerSample = this::batteryLog;
    private android.os.PowerManager thermalService;
    private boolean watchingBattery, headsetCharging;
    private float batteryTemp=Float.NaN;
    private int thermalStatus=-1, headsetLevel=-1;
    private String controlPower() {
        int[] cb=nativeControllerBattery();
        String ctl=(cb[0]>=0 ? " · "+I18n.t("I ")+cb[0]+"%" : "")
                  +(cb[1]>=0 ? " · "+I18n.t("D ")+cb[1]+"%" : "");
        String temperature=Float.isNaN(batteryTemp) ? "" : I18n.t("Temperatura ")+String.format(java.util.Locale.getDefault(),"%.1f °C",batteryTemp);
        return I18n.t("Visor ")+(headsetLevel<0?"—":headsetLevel+"%")+ctl+"\n"+temperature;
    }
    /// Solo lo muestra: VRmin no baja nada por la temperatura (de eso se encarga el visor)
    private void updateHeat() {
        if (isDestroyed() || isFinishing()) return;
        Panel cp=panels.get(CONTROL_ID);
        if(cp!=null && cp.root!=null) {
            TextView label=cp.root.findViewWithTag("visorPower");
            if(label!=null) {
                String value=controlPower();
                if(!value.contentEquals(label.getText())) label.setText(value);
            }
        }
    }
    private void readPower(android.content.Intent intent) {
        if(intent==null) return;
        int status=intent.getIntExtra(android.os.BatteryManager.EXTRA_STATUS,-1);
        headsetCharging=status==android.os.BatteryManager.BATTERY_STATUS_CHARGING || status==android.os.BatteryManager.BATTERY_STATUS_FULL;
        int raw=intent.getIntExtra(android.os.BatteryManager.EXTRA_TEMPERATURE,Integer.MIN_VALUE);
        int level=intent.getIntExtra(android.os.BatteryManager.EXTRA_LEVEL,-1);
        int scale=intent.getIntExtra(android.os.BatteryManager.EXTRA_SCALE,100);
        if(raw!=Integer.MIN_VALUE) batteryTemp=raw/10f;
        if(level>=0 && scale>0) headsetLevel=Math.round(100f*level/scale);
        // (con su nombre cada uno: el porcentaje solo se leía como la temperatura)
        batteryReading=headsetLevel<0?null:I18n.t("Batería ")+headsetLevel+"%"+(Float.isNaN(batteryTemp)?"":" · "+I18n.t("Temperatura ")+String.format(java.util.Locale.getDefault(),"%.1f °C",batteryTemp));
    }
    private final android.content.BroadcastReceiver batteryEvents=new android.content.BroadcastReceiver(){
        @Override public void onReceive(Context c, android.content.Intent intent) {
            readPower(intent);
            updateHeat();
        }
    };
    private final android.os.PowerManager.OnThermalStatusChangedListener thermalEvents=status->{
        thermalStatus=status;
        updateHeat();
    };
    private void watchHeat() {
        try {
            readPower(registerReceiver(batteryEvents,new android.content.IntentFilter(android.content.Intent.ACTION_BATTERY_CHANGED)));
            watchingBattery=true;
        } catch (RuntimeException e) { OsLog.fallo(e); }
        try {
            android.os.PowerManager service=getSystemService(android.os.PowerManager.class);
            thermalStatus=service.getCurrentThermalStatus();
            service.addThermalStatusListener(getMainExecutor(),thermalEvents);
            thermalService=service;
        } catch (RuntimeException e) { OsLog.fallo(e); }
        updateHeat();
    }

    private long currentSum; private int currentN;
    private void readCurrent() {
        android.os.BatteryManager bm = getSystemService(android.os.BatteryManager.class);
        int now = bm == null ? Integer.MIN_VALUE : bm.getIntProperty(android.os.BatteryManager.BATTERY_PROPERTY_CURRENT_NOW);
        if (now != Integer.MIN_VALUE) { currentSum += Math.abs((long) now); currentN++; }
    }
    private final Runnable currentTick = new Runnable() {
        @Override public void run() { if (isDestroyed() || isFinishing()) return; readCurrent(); checkMacMemory(); ui.postDelayed(this, 2000); }
    };
    private void batteryLog() {
        if (isDestroyed() || isFinishing()) return;
        try {
            android.content.Intent bi = registerReceiver(null, new android.content.IntentFilter(android.content.Intent.ACTION_BATTERY_CHANGED));
            android.os.BatteryManager bm = getSystemService(android.os.BatteryManager.class);
            int lvl = bi == null ? -1 : bi.getIntExtra(android.os.BatteryManager.EXTRA_LEVEL, -1);
            int raw = bi==null ? Integer.MIN_VALUE : bi.getIntExtra(android.os.BatteryManager.EXTRA_TEMPERATURE,Integer.MIN_VALUE);
            float temp = raw==Integer.MIN_VALUE ? Float.NaN : raw/10f;
            boolean plugged = bi != null && bi.getIntExtra(android.os.BatteryManager.EXTRA_PLUGGED, 0) != 0;
            // (el promedio de los 30 s: una sola lectura salta mucho y no dice cuánto se gastó)
            readCurrent();
            long uA=currentN==0?0:currentSum/currentN;
            currentSum=0; currentN=0;
            int scale=bi==null?100:bi.getIntExtra(android.os.BatteryManager.EXTRA_SCALE,100);
            if(lvl>=0 && scale>0) lvl=Math.round(100f*lvl/scale);
            readPower(bi);
            String info = nativePowerInfo()+" · Android EXTRA_TEMPERATURE "+(raw==Integer.MIN_VALUE?"s/d":String.valueOf(raw))
                    +" · salud Android "+(bi==null?-1:bi.getIntExtra(android.os.BatteryManager.EXTRA_HEALTH,-1))
                    +" · descartes secundarios "+StreamDecoder.skipped.getAndSet(0);
            android.os.PowerManager power = getSystemService(android.os.PowerManager.class);
            try { if(power!=null) thermalStatus=power.getCurrentThermalStatus(); } catch (RuntimeException e) { OsLog.fallo(e); }
            if (thermalStatus >= 0) info += " · estado térmico Android " + thermalStatus + "/6";
            updateHeat(); // También funciona si el sistema no envía eventos.
            if(activityResumed) {
                energyHistory.sample(this,SystemClock.elapsedRealtime(),lvl,temp,plugged,thermalStatus>=3,
                    inGameNow?-1:prefs().getInt("env",3),Link.I.isConnected());
                if(settingsApp!=null) settingsApp.refreshEnergy();
            }
            info += " · reloj ms "+SystemClock.elapsedRealtime()+" · espacio "+prefs().getInt("env",3);
            org.json.JSONObject displayState=Link.I.state();
            if(displayState!=null) {
                double aspect=displayState.optDouble("ultrawide",0);
                info+=" · formato "+(aspect<=0?"normal":aspect<3?"21x9":"32x9");
            }
            info += " · cine " + (nativeCinemaActive()?"sí":"no")
                  + " · modo teclado " + prefs().getInt("physicalKeyboard",0);
            info += " · tope solicitado Mac " + DeskUi.videoLimit(prefs()) + " fps";
            // (los cuadros del escritorio vienen sumados: se pasan a cuadros por segundo)
            java.util.regex.Matcher m = java.util.regex.Pattern.compile("escritorio (\\d+) cuadros").matcher(info);
            if (m.find()) {
                long n = Long.parseLong(m.group(1));
                long now = SystemClock.elapsedRealtime();
                long elapsed = now - lastDeskMs;
                String fps = lastDeskFrames < 0 || n < lastDeskFrames || elapsed <= 0 ? "-"
                        : String.valueOf(Math.round((n - lastDeskFrames) * 1000.0 / elapsed));
                info = m.replaceFirst("escritorio " + fps + " cuadros/s");
                lastDeskMs = now;
                lastDeskFrames = n;
            }
            org.json.JSONObject o = new org.json.JSONObject();
            o.put("type", "log");
            if (!xrExtsLogged && Link.I.isConnected()) {   // (una vez: qué puede este visor)
                xrExtsLogged = true;
                try { Link.I.send(new org.json.JSONObject().put("type", "log").put("msg", "Extensiones OpenXR: " + nativeXrExtensions()).toString()); } catch (Exception ignored) { }
            }
            int[] cb = nativeControllerBattery();   // (los controles: si el Quest no los cuenta, se dice)
            String ctl = cb[4] == 0 ? "controles: el Quest no los cuenta" : "controles " + (cb[0] < 0 ? "-" : cb[0] + "%") + " " + (cb[1] < 0 ? "-" : cb[1] + "%");
            o.put("msg", String.format(java.util.Locale.US, "Batería: %d %%%s · %.2f A · batería %.1f °C · %s · %s", lvl, plugged ? " (cargando)" : "", uA / 1e6, temp, info, ctl));
            Link.I.send(o.toString());
        } catch (Exception e) { OsLog.fallo(e); }
        ui.postDelayed(powerSample, 30000);
    }

    private MenuUi mainMenu() { Panel tv = panels.get(TV_ID); return tv == null ? null : tv.menu; }

    // ------------------------------------------------------------------ VRmin OS: los efectos de una ventana
    /// Un puntito a la derecha de la barrita (como el de cerrar, a la izquierda) abre un menú pegado a la ventana, no
    /// otra ventana: el 3D (apagado, IA, lado a lado o arriba y abajo) y, aparte, la curva.
    private static final int FX_MENU_ID = 0x2FFFFFB2;
    private int fxOwner = -1;
    void onFxDot(int id) { runOnUiThread(() -> { if (fxOwner == id) closeFxMenu(); else openFxMenu(id); }); }
    private static final int FX_DISPLAY=0, FX_LIGHT=1, FX_KEYS=2, FX_DEPTH=3;
    private int fxPage=FX_DISPLAY;
    private int fxScroll;
    private void closeFxMenu() {
        fxPage=FX_DISPLAY;
        fxScroll=0;
        if (fxOwner < 0) return;
        fxOwner = -1;
        closePanel(FX_MENU_ID);
    }
    private void openFxMenu(int id) { openFxMenu(id,FX_DISPLAY); }
    private void openFxMenu(int id,int page) {
        closeFxMenu();
        fxPage=page;
        Panel owner = panels.get(id);
        if (owner == null) return;
        final boolean sized = id == TV_ID;   // (con la sección del tamaño, más alto)
        Panel m = createPanel(FX_MENU_ID, 476, sized ? 330 : 258, 0.395f, false);
        if (m == null) return;
        fxOwner = id;
        nativeAttachPanel(FX_MENU_ID, id);
        nativeSetDock(FX_MENU_ID, 2);
        nativeSetCorner(FX_MENU_ID, 22 * DENSITY);
        show(m, fxMenuView(m, id, owner));
    }
    /// El menú de efectos de esa ventana, si está abierto, otra vez (por ejemplo, la curva cambió sola con el tamaño)
    private void refreshFx(int id) {
        if (fxOwner != id) return;
        Panel m = panels.get(FX_MENU_ID), o = panels.get(id);
        if (m != null && o != null) show(m, fxMenuView(m, id, o));
    }
    private View widthChoices(Context c,Runnable done) {
        double width=prefs().getFloat("ultrawide",0f);
        int selected=width<=0?0:width<3?1:2;
        return OsScreens.segments(c,new String[]{I18n.t("Normal"),I18n.t("Ancha"),I18n.t("Ultra ancha")},
            selected,true,k->{
                if(k==selected) return;
                double aspect=k==0?0:k==1?21./9.:32./9.;
                osActions.setUltrawide(aspect);
                done.run();
            });
    }

    private View fxRow(Context c,String name,String help,boolean on,java.util.function.Consumer<Boolean> select) {
        android.widget.LinearLayout row=OsScreens.row(c);
        row.setGravity(android.view.Gravity.CENTER_VERTICAL);
        row.setPadding(Ui.dp(c,12),Ui.dp(c,5),Ui.dp(c,12),Ui.dp(c,5));
        android.widget.LinearLayout labels=new android.widget.LinearLayout(c);
        labels.setOrientation(android.widget.LinearLayout.VERTICAL);
        labels.addView(OsScreens.text(c,name,17,true));
        TextView detail=OsScreens.text(c,help,14,false);
        detail.setTextColor(WidgetKit.sub());
        if(!help.isEmpty()) labels.addView(detail);
        row.addView(labels,new android.widget.LinearLayout.LayoutParams(0,-2,1));
        View toggle=OsScreens.toggle(c,on,select);
        toggle.setContentDescription(name);
        row.addView(toggle);
        row.setOnClickListener(v->toggle.performClick());
        android.widget.LinearLayout.LayoutParams lp=new android.widget.LinearLayout.LayoutParams(-1,-2);
        lp.bottomMargin=Ui.dp(c,5);row.setLayoutParams(lp);
        return row;
    }
    private static void repeatStep(View button,Runnable step) {
        button.setOnClickListener(v->step.run());
        button.setOnLongClickListener(v->{
            step.run();
            v.postDelayed(new Runnable(){
                public void run(){
                    if(!v.isPressed() || !v.isAttachedToWindow() || !v.isEnabled()) return;
                    step.run(); v.postDelayed(this,55);
                }
            },55);
            return true;
        });
    }
    private void curveControls(Context c,android.widget.LinearLayout body,int id,Panel owner) {
        boolean en=I18n.english();
        if(id==TV_ID && screenFixedNow()) {
            body.addView(OsScreens.note(c,en?"This screen is fixed. Switch to a floating window to adjust curvature.":
                    "Esta pantalla es fija. Volvé a una ventana flotante para ajustar la curva."),OsScreens.wrap(c,18));
            return;
        }
        owner.curveP=Math.round(nativeGetCurve(id)*100f);
        android.widget.LinearLayout group=OsScreens.group(c);
        int inset=Ui.dp(c,12);
        group.setPadding(inset,Ui.dp(c,6),inset,Ui.dp(c,6));
        android.widget.LinearLayout heading=new android.widget.LinearLayout(c);
        heading.setGravity(android.view.Gravity.CENTER_VERTICAL);
        TextView caption=OsScreens.text(c,I18n.t("Curva"),17,true);
        caption.setAccessibilityHeading(true);
        Ui.leadingIcon(caption,"curve",20,WidgetKit.accentInk());
        heading.addView(caption,new android.widget.LinearLayout.LayoutParams(0,-2,1f));
        TextView percent=OsScreens.text(c,"",17,true);
        heading.addView(percent);
        group.addView(heading);
        android.widget.LinearLayout adjust=new android.widget.LinearLayout(c);
        adjust.setGravity(android.view.Gravity.CENTER_VERTICAL);
        android.widget.SeekBar rail=seek(c);
        rail.setPadding(Ui.dp(c,12),0,Ui.dp(c,12),0);
        rail.setSplitTrack(false);
        rail.setContentDescription(I18n.t("Curva"));
        TextView less=OsScreens.button(c,"−",false,null);
        TextView more=OsScreens.button(c,"+",false,null);
        less.setContentDescription(en?"Decrease curvature":"Reducir curva");
        more.setContentDescription(en?"Increase curvature":"Aumentar curva");
        int size=Ui.dp(c,44);
        adjust.addView(less,size,size);
        adjust.addView(rail,new android.widget.LinearLayout.LayoutParams(0,size,1f));
        adjust.addView(more,size,size);
        group.addView(adjust,OsScreens.fullRow(c,2));
        int[] amounts={0,25,50,75};
        String[] labels=en?new String[]{"Flat","Subtle","Medium","Strong"}:
                new String[]{"Plana","Suave","Media","Fuerte"};
        android.widget.LinearLayout presets=new android.widget.LinearLayout(c);
        TextView[] buttons=new TextView[amounts.length];
        Runnable paint=()->{
            int n=owner.curveP;
            if(rail.getProgress()!=n) rail.setProgress(n);
            percent.setText(n+" %");
            less.setEnabled(n>0); more.setEnabled(n<100);
            less.setAlpha(n>0?1f:.38f); more.setAlpha(n<100?1f:.38f);
            for(int i=0;i<buttons.length;i++) {
                boolean selected=n==amounts[i];
                TextView b=buttons[i];
                if(b.isSelected()==selected) continue;
                b.setSelected(selected);
                b.setBackground(OsScreens.actionSurface(c,selected));
                Theme.apply(b);
            }
        };
        java.util.function.IntConsumer change=value->{
            setCurve(id,owner,value);
            paint.run();
        };
        for(int i=0;i<amounts.length;i++){
            int amount=amounts[i];
            TextView b=OsScreens.button(c,labels[i],false,v->change.accept(amount));
            buttons[i]=b;
            b.setTag("accentChoice");
            b.setPadding(0,0,0,0);
            b.setContentDescription(labels[i]+" · "+amount+" %");
            android.widget.LinearLayout.LayoutParams lp=new android.widget.LinearLayout.LayoutParams(0,size,1f);
            if(i>0) lp.leftMargin=Ui.dp(c,6);
            presets.addView(b,lp);
        }
        group.addView(presets,OsScreens.fullRow(c,4));
        repeatStep(less,()->change.accept(owner.curveP-1));
        repeatStep(more,()->change.accept(owner.curveP+1));
        rail.setOnSeekBarChangeListener(seekListener(change));
        paint.run();
        body.addView(group,OsScreens.fullRow(c,6));
    }

    private View fxMenuView(Panel m, int id, Panel owner) {
        Context c = m.pres.getContext();
        android.widget.LinearLayout b = new android.widget.LinearLayout(c);
        b.setOrientation(android.widget.LinearLayout.VERTICAL);
        int pad = Ui.dp(c, 16);
        b.setPadding(pad, Ui.dp(c, 10), pad, Ui.dp(c,6));
        android.widget.ScrollView sheet=new android.widget.ScrollView(c);
        OsScreens.scrollCue(sheet);
        android.widget.LinearLayout frame=new android.widget.LinearLayout(c);
        frame.setOrientation(android.widget.LinearLayout.VERTICAL);
        frame.setBackground(Ui.glass(c,22,255));
        frame.setClipToOutline(true);
        sheet.setClipToOutline(true);
        sheet.addView(b);
        final int mode=mode3D(id,owner);
        final boolean en=I18n.english();
        android.widget.LinearLayout head=new android.widget.LinearLayout(c);
        head.setGravity(android.view.Gravity.CENTER_VERTICAL);
        head.setContentDescription(en?"Window controls":"Controles de ventana");
        if(id!=Widgets.GROUP_ID && !"group".equals(nativeLayoutSlot(2,id,null))) {
            boolean locked="1".equals(nativeLayoutSlot(2,id,null));
            View lock=new View(c);
            lock.setContentDescription(locked?(en?"Unlock position":"Desbloquear posición"):(en?"Lock position":"Bloquear posición"));
            lock.setBackground(OsScreens.actionSurface(c,locked));
            lock.setForeground(Icons.of(c,locked?"lock":"unlock",21,locked?WidgetKit.ON_ACCENT:WidgetKit.text()));
            lock.setForegroundGravity(android.view.Gravity.CENTER);
            lock.setSelected(locked);
            lock.setOnClickListener(v->{nativeLayoutSlot(3,id,null);refreshFx(id);});
            android.widget.LinearLayout.LayoutParams lp=new android.widget.LinearLayout.LayoutParams(Ui.dp(c,44),Ui.dp(c,44));
            lp.rightMargin=Ui.dp(c,8);
            head.addView(lock,lp);
        }
        View done=new View(c);
        done.setContentDescription(en?"Close":"Cerrar");
        done.setBackground(OsScreens.actionSurface(c,false));
        done.setForeground(Icons.of(c,"close",18,WidgetKit.text()));
        done.setForegroundGravity(android.view.Gravity.CENTER);
        done.setOnClickListener(v->closeFxMenu());
        head.addView(done,Ui.dp(c,44),Ui.dp(c,44));
        head.setPadding(Ui.dp(c,10),Ui.dp(c,8),Ui.dp(c,10),0);
        frame.addView(head);
        java.util.ArrayList<Integer> pages=new java.util.ArrayList<>();
        pages.add(FX_DISPLAY);
        if(env!=Panos.ROOM && id==TV_ID) pages.add(FX_LIGHT);
        if(id==TV_ID) pages.add(FX_KEYS);
        pages.add(FX_DEPTH);
        if(!pages.contains(fxPage)){ fxPage=FX_DISPLAY; fxScroll=0; }
        final int page=fxPage;
        String[] names=en?new String[]{"Display","Lighting","Keyboard","3D"}:
                new String[]{"Pantalla","Luz","Teclado","3D"};
        String[] tabs=new String[pages.size()];
        for(int i=0;i<tabs.length;i++) tabs[i]=names[pages.get(i)];
        View nav=OsScreens.segments(c,tabs,pages.indexOf(page),true,k->{
            if(page==pages.get(k)) return;
            fxPage=pages.get(k);
            fxScroll=0;
            refreshFx(id);
        });
        android.widget.LinearLayout.LayoutParams navLp=new android.widget.LinearLayout.LayoutParams(0,-2,1);
        navLp.rightMargin=Ui.dp(c,8);
        head.addView(nav,0,navLp);
        frame.addView(sheet,new android.widget.LinearLayout.LayoutParams(-1,0,1f));
        int previous=fxScroll;
        sheet.post(()->sheet.scrollTo(0,previous));
        sheet.setOnScrollChangeListener((v,x,y,ox,oy)->{
            if(fxOwner==id && fxPage==page && m.root==frame) fxScroll=y;
        });
        if(page==FX_DISPLAY) {
            if(id==TV_ID) {
                b.addView(widthChoices(c,()->refreshFx(id)),OsScreens.fullRow(c,0));
            } else if(owner.win != null) {
                int cap = owner.win.fpsCap();
                int[] rates = {0, 15, 30, 60};
                b.addView(OsScreens.segments(c, new String[]{"Auto","15 FPS","30 FPS","60 FPS"},
                    cap==15?1:cap==30?2:cap==60?3:0, true, k -> {
                        if (rates[k] != cap) { owner.win.setFpsCap(rates[k]); refreshFx(id); }
                    }), OsScreens.fullRow(c,0));
            }
            curveControls(c,b,id,owner);
            return frame;
        }
        if(page==FX_LIGHT) {
            b.addView(fxRow(c,I18n.t("Cine"),"",nativeCinemaActive(),on->{
                if(nativeCinemaActive()!=on) { nativeToggleCinema(); OsLog.i(on ? "Cine: sí" : "Cine: no"); } refreshFx(id);
            }));
            if(nativeCinemaActive()) b.addView(effectSlider(c,I18n.t("Oscuridad"),
                (prefs().getInt("focusStrength",65)-20)*100/80,false,value->{   // (la misma que en Ajustes › Ventanas)
                    prefs().edit().putInt("focusStrength",20+Math.round(value*.8f)).apply();
                    applyWorkspace(prefs());
                }));
            b.addView(fxRow(c,I18n.t("Luz de la pantalla"),"",prefs().getBoolean("screenGlow",false),on->{
                prefs().edit().putBoolean("screenGlow",on).apply();
                applyVisuals(prefs()); refreshFx(id);
            }));
            return frame;
        }
        if(page==FX_KEYS){
            keyboardOptions(c,b,prefs(),()->refreshFx(id));
            return frame;
        }
        b.addView(OsScreens.segments(c,new String[]{en?"Off":"Apagado",en?"AI depth":"Relieve IA","SBS",en?"Top/bottom":"Arriba/abajo"},mode,true,
            k->{if(k!=mode){setMode3D(id,owner,k); refreshFx(id);}}));
        if(mode==1) {
            b.addView(effectSlider(c,I18n.t("Intensidad del 3D"),strength3D(id,owner),false,
                value->setStrength3D(id,owner,value)));
        } else if(mode>=2) {
            android.widget.LinearLayout zoom=new android.widget.LinearLayout(c);
            zoom.setGravity(android.view.Gravity.CENTER_VERTICAL);
            zoom.addView(effectSlider(c,"Zoom",owner.zoomP,true,value->{
                owner.zoomP=value;
                nativeSetZoom(id,1f+.03f*value);
            }),new android.widget.LinearLayout.LayoutParams(0,-2,1));
            TextView reset=OsScreens.button(c,"×1",false,v->{
                owner.zoomP=0; nativeSetZoom(id,1f); refreshFx(id);
            });
            reset.setContentDescription(en?"Reset zoom":"Restablecer zoom");
            zoom.addView(reset);
            b.addView(zoom);
            b.addView(fxRow(c,en?"Swap eyes":"Invertir ojos","",owner.swapEyes,on->{
                owner.swapEyes=on;
                nativeSwapEyes(id,owner.swapEyes);
                refreshFx(id);
            }));
        } else {
            TextView guide=OsScreens.text(c,en?"AI adds depth. SBS and top/bottom require stereo video.":
                "La IA agrega relieve. SBS y arriba/abajo requieren video 3D.",14,false);
            guide.setTextColor(WidgetKit.sub());
            b.addView(guide,OsScreens.wrap(c,10));
        }
        return frame;
    }

    private View effectSlider(Context c,String name,int progress,boolean zoom,java.util.function.IntConsumer change) {
        android.widget.SeekBar slider=seek(c);
        slider.setContentDescription(name);
        slider.setProgress(progress);
        TextView value=OsScreens.text(c,"",15,true);
        java.util.function.IntConsumer display=n->value.setText(name+"  "+(zoom?
            String.format(java.util.Locale.US,"×%.2f",1+.03*n):n+"%"));
        display.accept(progress);
        slider.setOnSeekBarChangeListener(seekListener(n->{display.accept(n);change.accept(n);}));
        return seekRow(c,value,slider);
    }

    /// Botón que no se puede usar en esta pantalla: gris, y al tocarlo explica por qué
    private static void grey(TextView b, Runnable why) {
        b.setAlpha(0.28f);
        b.setOnClickListener(v -> why.run());
    }

    /// Panel con un control en % que se mueve de a poco: arrastrar es relativo (todo el ancho = 30%), − / + de a «step».
    /// Devuelve {panel, control, repintar}.
    private Object[] stepPanel(Context c, android.widget.FrameLayout pop, String name,
                               java.util.function.IntSupplier get, java.util.function.IntConsumer set, int step, float gain) {
        android.widget.LinearLayout box = popBox(c);
        android.widget.SeekBar rail = seek(c);
        TextView label = Ui.label(c, "", 14, Ui.TEXT, true);
        android.widget.LinearLayout row = (android.widget.LinearLayout) seekRow(c, label, rail);
        box.addView(row);
        Runnable paint = () -> {
            int p = get.getAsInt();
            if (rail.getProgress() != p) rail.setProgress(p);
            label.setText(name + "  " + p + "%");
        };
        final float[] sx = new float[1];
        final int[] sp = new int[1];
        rail.setOnTouchListener((v, e) -> {
            switch (e.getActionMasked()) {
                case MotionEvent.ACTION_DOWN: sx[0] = e.getX(); sp[0] = get.getAsInt(); return true;
                case MotionEvent.ACTION_MOVE: {
                    int p = Math.max(0, Math.min(100, Math.round(sp[0] + (e.getX() - sx[0]) / Math.max(1, v.getWidth()) * gain)));
                    if (p != get.getAsInt()) { set.accept(p); paint.run(); }
                    return true;
                }
                default: return true;
            }
        });
        TextView less = Ui.circle(c, ""), more = Ui.circle(c, "");
        Icons.on(less, "minus", 18); Icons.on(more, "plus", 18);
        for (TextView b : new TextView[]{less, more}) {
            b.setBackground(Ui.hoverable(c, Color.argb(30, 255, 255, 255), 23, false));
        }
        less.setOnClickListener(v -> { set.accept(Math.max(0, get.getAsInt() - step)); paint.run(); });
        more.setOnClickListener(v -> { set.accept(Math.min(100, get.getAsInt() + step)); paint.run(); });
        row.addView(less, 1, new android.widget.LinearLayout.LayoutParams(Ui.dp(c, 40), Ui.dp(c, 40)));
        row.addView(more, new android.widget.LinearLayout.LayoutParams(Ui.dp(c, 40), Ui.dp(c, 40)));
        pop.addView(box, new android.widget.FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT, android.view.Gravity.BOTTOM));
        paint.run();
        return new Object[]{box, rail, paint};
    }

    private void closeWindow(int id) {
        tornWins.remove(id);
        if (id == SETTINGS_ID && settingsApp != null) { settingsApp.dispose(); settingsApp = null; }
        Panel p = panels.remove(id);
        if (p == null) return;
        removeToolbars(id);   // sus barras de botones
        noTouch.remove(id);
        if (p.win != null) p.win.destroyed();
        release(p);
        nativeDestroyPanel(id);
    }
}
