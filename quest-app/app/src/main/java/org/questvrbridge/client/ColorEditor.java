package org.questvrbridge.client;

import android.content.Context;
import android.graphics.*;
import android.graphics.drawable.GradientDrawable;
import android.text.*;
import android.view.*;
import android.widget.*;
import java.util.Locale;
import java.util.function.IntConsumer;

/** Draft in HSV for dragging, exact RGB for text entry. Commit only on Apply. */
final class ColorEditor extends LinearLayout {
    final View swatch;
    private final float[] hsv=new float[3];
    private final EditText[] fields=new EditText[4];
    private final GradientDrawable sample=new GradientDrawable();
    private final Ui.Slider brightness;
    private final Wheel wheel;
    private final TextView apply, message;
    private final boolean en=I18n.english();
    private boolean updating;
    private int draft;
    private int d(int v){ return Ui.dp(getContext(),v); }

    ColorEditor(Context c,int initial,IntConsumer commit) {
        super(c);
        setOrientation(VERTICAL);
        Color.colorToHSV(initial,hsv);
        LinearLayout editor=new LinearLayout(c);
        editor.setOrientation(VERTICAL);
        swatch=new View(c){
            private final Paint brush=new Paint(Paint.ANTI_ALIAS_FLAG);
            private Shader gradient;
            @Override protected void onSizeChanged(int w,int h,int ow,int oh){
                gradient=new SweepGradient(w*.5f,h*.5f,new int[]{Color.RED,Color.YELLOW,Color.GREEN,Color.CYAN,Color.BLUE,Color.MAGENTA,Color.RED},null);
            }
            @Override protected void onDraw(Canvas canvas) {
                float radius=getWidth()*.5f;
                brush.setShader(null);brush.setColor(WidgetKit.text());
                canvas.drawCircle(radius,radius,radius,brush);
                brush.setShader(gradient);
                canvas.drawCircle(radius,radius,radius-d(WidgetKit.accentIndex<0?3:1),brush);
            }
        };
        swatch.setTag("exactColor");
        swatch.setContentDescription(en?"Custom color":"Color personalizado");
        swatch.setOnClickListener(v->{
            editor.setVisibility(editor.getVisibility()==GONE?VISIBLE:GONE);
            if(editor.getVisibility()==GONE) setDraft(initial,-1);
            else editor.post(()->editor.requestRectangleOnScreen(new Rect(0,0,editor.getWidth(),editor.getHeight())));
        });

        addView(editor,new LayoutParams(-1,-2));
        editor.setVisibility(GONE);
        LinearLayout top=new LinearLayout(c);
        top.setGravity(Gravity.CENTER_VERTICAL);
        editor.addView(top);
        wheel=new Wheel(c);
        top.addView(wheel,new LayoutParams(d(166),d(166)));
        LinearLayout values=new LinearLayout(c);
        values.setOrientation(VERTICAL);
        values.setPadding(d(10),0,0,0);
        top.addView(values,new LayoutParams(0,-2,1));
        LinearLayout hex=new LinearLayout(c);
        hex.setGravity(Gravity.CENTER_VERTICAL);
        sample.setCornerRadius(d(13));
        sample.setStroke(d(1),0x88aaaaaa);
        View preview=new View(c);
        preview.setTag("exactColor"); preview.setBackground(sample);
        hex.addView(preview,new LayoutParams(d(42),d(42)));
        hex.addView(field(0,"HEX"),cell());
        values.addView(hex);
        TextView label=OsScreens.note(c,en?"Red    Green    Blue":"Rojo    Verde    Azul");
        label.setGravity(Gravity.CENTER);
        values.addView(label);
        LinearLayout rgb=new LinearLayout(c);
        for(int i=1;i<=3;i++) rgb.addView(field(i,"RGB".substring(i-1,i)),cell());
        values.addView(rgb);
        message=OsScreens.note(c,"");
        editor.addView(message);
        brightness=new Ui.Slider(c);
        brightness.setMax(1000);
        brightness.setContentDescription(en?"Brightness":"Brillo");
        brightness.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener(){
            public void onStartTrackingTouch(SeekBar s){}
            public void onStopTrackingTouch(SeekBar s){}
            public void onProgressChanged(SeekBar s,int value,boolean user){
                if(user){hsv[2]=value/1000f;setDraft(Color.HSVToColor(hsv),-2);}
            }
        });
        editor.addView(brightness,new LayoutParams(-1,d(44)));
        LinearLayout actions=new LinearLayout(c);
        actions.addView(OsScreens.button(c,I18n.t("Cancelar"),false,v->{
            setDraft(initial,-1); editor.setVisibility(GONE);
        }),cell());
        apply=OsScreens.button(c,en?"Apply":"Aplicar",true,v->commit.accept(draft));
        actions.addView(apply,cell());
        editor.addView(actions);
        setDraft(initial,-1);
    }
    private LayoutParams cell(){
        LayoutParams lp=new LayoutParams(0,d(44),1);
        lp.leftMargin=d(4); return lp;
    }
    private EditText field(int index,String name) {
        EditText e=fields[index]=new EditText(getContext());
        OsScreens.field(getContext(),e);
        e.setPadding(d(2),0,d(2),0);
        e.setGravity(Gravity.CENTER); e.setTypeface(Typeface.MONOSPACE);
        e.setHint(name); e.setContentDescription(name);
        e.setSelectAllOnFocus(true);
        e.setInputType(index==0?InputType.TYPE_CLASS_TEXT|InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS:InputType.TYPE_CLASS_NUMBER);
        e.addTextChangedListener(new TextWatcher(){
            public void beforeTextChanged(CharSequence s,int start,int count,int after){}
            public void onTextChanged(CharSequence s,int start,int before,int count){}
            public void afterTextChanged(Editable text){
                if(updating) return;
                try {
                    int color;
                    if(index==0){
                        String h=text.toString().trim();
                        if(!h.matches("#?[0-9a-fA-F]{6}")) throw new NumberFormatException();
                        color=0xff000000|Integer.parseInt(h.replace("#",""),16);
                    } else {
                        color=0xff000000;
                        for(int i=1;i<=3;i++){
                            int n=Integer.parseInt(fields[i].getText().toString());
                            if(n<0 || n>255) throw new NumberFormatException();
                            color|=n<<(24-8*i);
                        }
                    }
                    setDraft(color,index);
                } catch(NumberFormatException bad){
                    apply.setEnabled(false); apply.setAlpha(.45f);
                    message.setText(index==0?"HEX   ·   #F2B65A":"RGB   ·   0 – 255");
                }
            }
        });
        return e;
    }
    private void setDraft(int color,int source) {
        updating=true;
        draft=color;
        if(source!=-2) Color.colorToHSV(color,hsv);
        sample.setColor(color);
        brightness.setProgress(Math.round(hsv[2]*1000));
        for(int i=0;i<4;i++) if(i!=source) {
            String s=i==0?String.format(Locale.ROOT,"#%06X",color&0xffffff):Integer.toString((color>>(24-8*i))&255);
            if(!s.contentEquals(fields[i].getText())) fields[i].setText(s);
        }
        message.setText((en?"Brightness":"Brillo")+"   "+Math.round(hsv[2]*100)+"%");
        apply.setEnabled(true); apply.setAlpha(1);
        wheel.invalidate();
        updating=false;
    }
    private final class Wheel extends View {
        final Paint paint=new Paint(Paint.ANTI_ALIAS_FLAG);
        float x,y,r;
        Shader hues,white;
        Wheel(Context c){super(c); setContentDescription(en?"Hue and saturation":"Tono y saturación");}
        @Override protected void onSizeChanged(int w,int h,int oldW,int oldH){
            x=w*.5f;y=h*.5f;r=Math.max(1,Math.min(x,y)-d(10));
            hues=new SweepGradient(x,y,new int[]{Color.RED,Color.YELLOW,Color.GREEN,Color.CYAN,Color.BLUE,Color.MAGENTA,Color.RED},null);
            white=new RadialGradient(x,y,r,Color.WHITE,0x00ffffff,Shader.TileMode.CLAMP);
        }
        @Override protected void onDraw(Canvas canvas){
            paint.setStyle(Paint.Style.FILL);
            paint.setColor(Color.WHITE);
            paint.setShader(hues);canvas.drawCircle(x,y,r,paint);
            paint.setShader(white);canvas.drawCircle(x,y,r,paint);
            paint.setShader(null);
            paint.setColor(Color.argb(Math.round((1-hsv[2])*255),0,0,0));
            canvas.drawCircle(x,y,r,paint);
            double angle=Math.toRadians(hsv[0]);
            float a=x+r*hsv[1]*(float)Math.cos(angle),b=y+r*hsv[1]*(float)Math.sin(angle);
            paint.setStyle(Paint.Style.STROKE);paint.setStrokeWidth(d(4));paint.setColor(0xaa000000);
            canvas.drawCircle(a,b,d(7),paint);
            paint.setStrokeWidth(d(2));paint.setColor(Color.WHITE);canvas.drawCircle(a,b,d(7),paint);
        }
        @Override public boolean onTouchEvent(MotionEvent e) {
            float dx=e.getX()-x,dy=e.getY()-y;
            int action=e.getActionMasked();
            if(action==MotionEvent.ACTION_DOWN && Math.hypot(dx,dy)>r+d(9)) return false;
            getParent().requestDisallowInterceptTouchEvent(action!=MotionEvent.ACTION_CANCEL && action!=MotionEvent.ACTION_UP);
            if(action!=MotionEvent.ACTION_CANCEL){
                hsv[0]=(float)((Math.toDegrees(Math.atan2(dy,dx))+360)%360);
                hsv[1]=Math.min(1f,(float)Math.hypot(dx,dy)/r);
                setDraft(Color.HSVToColor(hsv),-2);
            }
            return true;
        }
    }
}
