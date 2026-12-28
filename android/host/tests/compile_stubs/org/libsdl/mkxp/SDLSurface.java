package org.libsdl.mkxp;

import android.content.Context;
import android.view.Surface;
import android.view.SurfaceHolder;
import android.view.SurfaceView;

/** Compile-only stub of SDL2's dedicated Android backend SurfaceView. */
public class SDLSurface extends SurfaceView {
    public boolean mIsSurfaceReady;

    public SDLSurface(Context context) { super(context); }
    public Surface getNativeSurface() { return null; }
    public void handlePause() {}
    public void handleResume() {}
    public void surfaceCreated(SurfaceHolder holder) {}
    public void surfaceChanged(SurfaceHolder holder, int format, int width, int height) {}
    public void surfaceDestroyed(SurfaceHolder holder) {}
}
