package com.core.input;
public interface InputSink {
    void send(int key, boolean down);
    void releaseAll();
    boolean performAction(int action);
}
