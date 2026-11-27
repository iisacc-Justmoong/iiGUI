package com.iisacc.iigui;

import android.app.Activity;
import android.app.Application;
import android.app.Dialog;
import android.app.Presentation;
import android.content.Context;
import android.hardware.display.DisplayManager;
import android.os.Bundle;
import android.os.Handler;
import android.view.Display;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.Surface;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.WindowManager;
import android.view.ViewGroup;
import android.widget.FrameLayout;

import java.lang.ref.WeakReference;

/** Android window/surface endpoint; rendering and widget state stay in iiGUI. */
public final class AndroidSecondaryWindowBridge {
    private AndroidSecondaryWindowBridge() {}
    private static native void nativeEvent(long peer,int type,Surface surface,ViewGroup parent,int a,int b,int c,int d,
                                           float x,float y,float pressure,long time,String message);
    private static native void nativeMotion(long peer,int action,int index,int device,int source,int buttons,int meta,int flags,
                                            long time,float scrollX,float scrollY,int[] ids,int[] tools,float[] values);
    private static native void nativeKey(long peer,int action,int code,int meta,int unicode,int shortcut,int device,int flags,long time);

    public static WindowSession create(Activity activity,long peer,int kind,int displayId,int width,int height,String title) {
        return new WindowSession(activity,peer,kind,displayId,width,height,title);
    }

    /** All peer access is serialized on the UI thread, including final retirement. */
    public static final class WindowSession implements Application.ActivityLifecycleCallbacks {
        private final WeakReference<Activity> owner;
        private final int kind,displayId,width,height;
        private final String title;
        private final Handler handler;
        private long peer;
        private Dialog dialog;
        private ViewGroup surfaceParent;
        private Application application;

        WindowSession(Activity activity,long peer,int kind,int displayId,int width,int height,String title) {
            owner=new WeakReference<>(activity);this.peer=peer;this.kind=kind;this.displayId=displayId;
            this.width=width;this.height=height;this.title=title;handler=new Handler(activity.getMainLooper());
        }
        public void start() {
            if (!handler.post(new Runnable() { @Override public void run() { show(); } }))
                throw new IllegalStateException("Cannot post Android secondary window request");
        }
        public void close() {
            if (!handler.post(new Runnable() { @Override public void run() {
                if (dialog!=null) dialog.dismiss(); else finish(5,"");
            }})) throw new IllegalStateException("Cannot post Android secondary window close");
        }
        private void show() {
            Activity activity=owner.get();
            if (peer==0) return;
            if (activity==null || activity.isFinishing() || activity.isDestroyed()) { finish(5,"");return; }
            try {
                if (kind==0) dialog=new Dialog(activity);
                else {
                    DisplayManager manager=(DisplayManager)activity.getSystemService(Context.DISPLAY_SERVICE);
                    Display display=manager==null ? null : manager.getDisplay(displayId);
                    if (display==null) throw new IllegalStateException("External display is unavailable");
                    dialog=new Presentation(activity,display);
                }
                application=activity.getApplication();application.registerActivityLifecycleCallbacks(this);
                dialog.setTitle(title);
                dialog.setCancelable(false);
                dialog.setOnKeyListener((window,code,event) -> { key(code,event);return true; });
                dialog.setOnDismissListener(ignored -> finish(5,""));
                WindowSurface surface=new WindowSurface(dialog.getContext(),this);
                surfaceParent=new FrameLayout(dialog.getContext());
                surfaceParent.addView(surface,new FrameLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT,ViewGroup.LayoutParams.MATCH_PARENT));
                dialog.setContentView(surfaceParent);
                dialog.show();
                if (dialog.getWindow()!=null) dialog.getWindow().setLayout(
                    width==0 ? WindowManager.LayoutParams.MATCH_PARENT : width,
                    height==0 ? WindowManager.LayoutParams.MATCH_PARENT : height);
                surface.requestFocus();
            } catch (RuntimeException error) {
                if (dialog!=null) { dialog.setOnDismissListener(null);dialog.dismiss();dialog=null; }
                finish(6,error.getMessage()==null ? "Cannot create Android secondary window" : error.getMessage());
            }
        }
        void emit(int type,Surface surface,int a,int b,int c,int d,float x,float y,float pressure,long time) {
            if (peer!=0) nativeEvent(peer,type,surface,surfaceParent,a,b,c,d,x,y,pressure,time,"");
        }
        void motion(MotionEvent event,int action,int history) {
            if (peer==0) return;
            int count=event.getPointerCount();if(count<1 || count>32) return;
            int[] ids=new int[count],tools=new int[count];float[] values=new float[count*5];
            for(int i=0;i<count;++i) {
                ids[i]=event.getPointerId(i);tools[i]=event.getToolType(i);
                values[i*5]=history<0 ? event.getX(i) : event.getHistoricalX(i,history);
                values[i*5+1]=history<0 ? event.getY(i) : event.getHistoricalY(i,history);
                values[i*5+2]=history<0 ? event.getPressure(i) : event.getHistoricalPressure(i,history);
                values[i*5+3]=history<0 ? event.getOrientation(i) : event.getHistoricalOrientation(i,history);
                values[i*5+4]=history<0 ? event.getAxisValue(MotionEvent.AXIS_TILT,i) :
                    event.getHistoricalAxisValue(MotionEvent.AXIS_TILT,i,history);
            }
            nativeMotion(peer,action,history<0 ? event.getActionIndex() : 0,event.getDeviceId(),event.getSource(),
                event.getButtonState(),event.getMetaState(),event.getFlags(),
                history<0 ? event.getEventTime() : event.getHistoricalEventTime(history),
                event.getAxisValue(MotionEvent.AXIS_HSCROLL),event.getAxisValue(MotionEvent.AXIS_VSCROLL),ids,tools,values);
        }
        void key(int code,KeyEvent event) {
            if(peer==0)return;
            int meta=event.getMetaState();
            int unmodified=meta & ~(KeyEvent.META_CTRL_MASK | KeyEvent.META_ALT_MASK | KeyEvent.META_META_MASK);
            nativeKey(peer,event.getAction(),code,meta,event.getUnicodeChar(),event.getUnicodeChar(unmodified),
                event.getDeviceId(),event.getFlags(),event.getEventTime());
        }
        private void finish(int type,String message) {
            long token=peer;if (token==0) return;peer=0;
            if (application!=null) { application.unregisterActivityLifecycleCallbacks(this);application=null; }
            dialog=null;surfaceParent=null;
            nativeEvent(token,type,null,null,0,0,0,0,0,0,0,0,message);
        }
        @Override public void onActivityDestroyed(Activity activity) {
            if (owner.get()==activity) { if (dialog!=null) dialog.dismiss(); else finish(5,""); }
        }
        @Override public void onActivityCreated(Activity activity,Bundle state) {}
        @Override public void onActivityStarted(Activity activity) {}
        @Override public void onActivityResumed(Activity activity) {}
        @Override public void onActivityPaused(Activity activity) {}
        @Override public void onActivityStopped(Activity activity) {}
        @Override public void onActivitySaveInstanceState(Activity activity,Bundle state) {}
    }

    private static final class WindowSurface extends SurfaceView implements SurfaceHolder.Callback {
        private final WindowSession session;
        WindowSurface(Context context,WindowSession session) {
            super(context);this.session=session;getHolder().addCallback(this);
            setFocusable(true);setFocusableInTouchMode(true);
        }
        @Override public void surfaceCreated(SurfaceHolder holder) {
            session.emit(0,holder.getSurface(),0,holder.getSurfaceFrame().width(),holder.getSurfaceFrame().height(),getResources().getDisplayMetrics().densityDpi,0,0,0,0);
        }
        @Override public void surfaceChanged(SurfaceHolder holder,int format,int width,int height) {
            session.emit(1,holder.getSurface(),format,width,height,getResources().getDisplayMetrics().densityDpi,0,0,0,0);
        }
        @Override public void surfaceDestroyed(SurfaceHolder holder) { session.emit(2,null,0,0,0,0,0,0,0,0); }
        @Override public boolean onTouchEvent(MotionEvent event) {
            int action=event.getActionMasked();
            if(action==MotionEvent.ACTION_MOVE || action==MotionEvent.ACTION_UP || action==MotionEvent.ACTION_POINTER_UP)
                for(int i=0;i<Math.min(event.getHistorySize(),4096);++i)session.motion(event,MotionEvent.ACTION_MOVE,i);
            session.motion(event,action,-1);
            return true;
        }
        @Override public boolean onGenericMotionEvent(MotionEvent event) { return onTouchEvent(event); }
        @Override public boolean onKeyDown(int code,KeyEvent event) { return key(code,event); }
        @Override public boolean onKeyUp(int code,KeyEvent event) { return key(code,event); }
        private boolean key(int code,KeyEvent event) {
            session.key(code,event);return true;
        }
    }
}
