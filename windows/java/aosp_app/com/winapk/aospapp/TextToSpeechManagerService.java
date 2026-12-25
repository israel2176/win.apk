// ITextToSpeechManager in this process ("texttospeech"), what AOSP's TextToSpeech asks system_server's
// TextToSpeechManagerService (frameworks/base/services/texttospeech) to be connected to an engine with: it
// binds the engine's service (INTENT_ACTION_TTS_SERVICE in the package named) and hands its binder over,
// with a session whose disconnect lets go of it. The engine a device comes with is Windows' voices here
// (com.macapk.loader.HostSpeechService); an app's own engine is bound the same way.
package com.winapk.aospapp;

import android.content.ComponentName;
import android.content.Context;
import android.content.Intent;
import android.content.ServiceConnection;
import android.os.IBinder;
import android.os.RemoteException;
import android.speech.tts.ITextToSpeechSession;
import android.speech.tts.ITextToSpeechSessionCallback;
import android.speech.tts.TextToSpeech;

public final class TextToSpeechManagerService {
    public void createSession(String engine, ITextToSpeechSessionCallback callback) throws RemoteException {
        // AOSP's service: no engine named is an error, as no such service is.
        if (engine == null) {
            callback.onError("Engine cannot be null");
            return;
        }
        Session session = new Session(android.app.ActivityThread.currentApplication(), callback);
        if (!session.bind(engine)) callback.onError("Failed to bind to " + engine);
    }

    /** One client's connection to an engine (TextToSpeechManagerPerUserService.TextToSpeechSessionConnection). */
    private static final class Session extends ITextToSpeechSession.Stub implements ServiceConnection {
        private final Context context;
        private final ITextToSpeechSessionCallback callback;
        private boolean bound;

        Session(Context context, ITextToSpeechSessionCallback callback) {
            this.context = context;
            this.callback = callback;
        }

        synchronized boolean bind(String engine) {
            Intent service = new Intent(TextToSpeech.Engine.INTENT_ACTION_TTS_SERVICE).setPackage(engine);
            return bound = context != null && context.bindService(service, this, Context.BIND_AUTO_CREATE);
        }

        @Override public void onServiceConnected(ComponentName name, IBinder engine) {
            try {
                callback.onConnected(this, engine);
            } catch (RemoteException e) {
                disconnect();
            }
        }

        @Override public void onServiceDisconnected(ComponentName name) {
            try {
                callback.onDisconnected();
            } catch (RemoteException e) {
                disconnect();
            }
        }

        @Override public synchronized void disconnect() {
            if (!bound) return;
            bound = false;
            context.unbindService(this);
        }
    }
}
