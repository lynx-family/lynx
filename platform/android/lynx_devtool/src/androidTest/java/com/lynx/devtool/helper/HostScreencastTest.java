// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
package com.lynx.devtool.helper;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertNotEquals;
import static org.junit.Assert.assertNotNull;
import static org.junit.Assert.assertNull;
import static org.junit.Assert.assertSame;
import static org.junit.Assert.assertTrue;

import android.app.Instrumentation;
import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Point;
import android.graphics.Rect;
import android.os.SystemClock;
import androidx.test.ext.junit.runners.AndroidJUnit4;
import androidx.test.platform.app.InstrumentationRegistry;
import com.lynx.tasm.LynxView;
import java.lang.ref.WeakReference;
import java.lang.reflect.Field;
import java.util.ArrayList;
import java.util.Collections;
import java.util.List;
import java.util.Map;
import java.util.concurrent.Callable;
import java.util.concurrent.atomic.AtomicReference;
import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;
import org.junit.After;
import org.junit.Before;
import org.junit.Test;
import org.junit.runner.RunWith;

/** Drives the host preview protocol on a private lease, one session at a time. */
@RunWith(AndroidJUnit4.class)
public class HostScreencastTest {
  private static final String CHANNEL = "LynxHostScreencast";
  private final Instrumentation mInstrumentation = InstrumentationRegistry.getInstrumentation();
  // In the app the window owns its views. The host registry holds only weak references.
  private final List<PreviewCard> mWindowCards = new ArrayList<>();
  private HostScreencast mHost;
  private Map<Integer, WeakReference<LynxView>> mViews;

  @Before
  @SuppressWarnings("unchecked")
  public void setUp() throws Exception {
    // The default constructor keeps each test's lease and capture loop isolated.
    mInstrumentation.runOnMainSync(() -> mHost = new HostScreencast());
    mViews = (Map<Integer, WeakReference<LynxView>>) read("mViews");
  }

  @After
  public void releaseLease() throws Exception {
    if (mHost != null && session() != null) {
      send(request("stop", (String) read("mToken")));
    }
  }

  @Test
  public void ignoresOtherChannelsAndInvalidCommands() throws Exception {
    mHost.onMessage("OtherChannel", -1, request("start", "lease").toString());
    mHost.onMessage(CHANNEL, -1, "not json");
    send(request("start", ""));
    send(request("start", String.join("", Collections.nCopies(129, "x"))));
    send(request("stop", "lease"));

    assertNull(session());
    assertEquals("", read("mToken"));
  }

  @Test
  public void startKeepsTheLeaseForItsTokenUntilItIsReleased() throws Exception {
    send(request("start", "first"));
    Object first = session();
    assertNotNull(first);
    assertEquals("first", read("mToken"));
    assertEquals(1, streamId());

    // Renewing the same lease keeps the stream instead of restarting it.
    send(request("start", "first"));
    assertSame(first, session());
    assertEquals(1, streamId());

    // A second owner cannot take over a lease that is still held.
    send(request("start", "second"));
    send(request("stop", "second"));
    send(request("heartbeat", "second"));
    assertSame(first, session());
    assertEquals("first", read("mToken"));

    send(request("stop", "first"));
    assertNull(session());
    assertEquals("", read("mToken"));

    send(request("start", "second"));
    assertNotEquals(first, session());
    assertEquals("second", read("mToken"));
    assertEquals(2, streamId());
  }

  @Test
  public void heartbeatRenewsTheLeaseAndExpiryReleasesIt() throws Exception {
    send(request("start", "lease"));
    assertNotNull(session());
    long shortLease = SystemClock.uptimeMillis() + 1000;
    field("mLeaseUntil").setLong(mHost, shortLease);

    send(request("heartbeat", "lease"));
    assertTrue((long) read("mLeaseUntil") > shortLease);

    Runnable leaseCheck = (Runnable) read("mLeaseCheck");
    mInstrumentation.runOnMainSync(leaseCheck);
    assertNotNull(session());

    field("mLeaseUntil").setLong(mHost, 0);
    mInstrumentation.runOnMainSync(leaseCheck);
    assertNull(session());
    assertEquals("", read("mToken"));

    // A check that outlives its lease has nothing left to release.
    mInstrumentation.runOnMainSync(leaseCheck);
    assertNull(session());
  }

  @Test
  public void reportsVisibleCardsAndTracksGeometryChanges() throws Exception {
    assertNull(onMain(() -> mHost.getView()));
    long empty = revision();
    assertEquals(0, cards().length());
    // Polling again without a window neither reports cards nor changes the revision.
    assertNull(onMain(() -> mHost.getView()));
    assertEquals(empty, revision());

    PreviewCard card = register(7, new Rect(10, 20, 110, 70));
    assertSame(card, onMain(() -> mHost.getView()));
    long withCard = revision();
    assertEquals(empty + 1, withCard);
    assertEquals(1, cards().length());
    JSONObject reported = cards().getJSONObject(0);
    assertEquals(7, reported.getInt("sessionId"));
    assertEquals(10, reported.getInt("x"));
    assertEquals(20, reported.getInt("y"));
    assertEquals(100, reported.getInt("width"));
    assertEquals(50, reported.getInt("height"));

    // Unchanged geometry does not produce a new revision.
    assertSame(card, onMain(() -> mHost.getView()));
    assertEquals(withCard, revision());

    // Cards outside the reported window are skipped without changing the revision.
    PreviewCard hidden = register(8, new Rect(0, 0, 40, 30));
    hidden.detach();
    assertSame(card, onMain(() -> mHost.getView()));
    assertEquals(1, cards().length());
    assertEquals(withCard, revision());

    card.setVisible(new Rect(0, 0, 40, 30));
    assertSame(card, onMain(() -> mHost.getView()));
    assertEquals(withCard + 1, revision());
    assertEquals(40, cards().getJSONObject(0).getInt("width"));

    // A card that leaves its window is no longer reported.
    card.detach();
    assertNull(onMain(() -> mHost.getView()));
    assertEquals(withCard + 2, revision());
    assertEquals(0, cards().length());

    // Collected views are dropped from the registry.
    mInstrumentation.runOnMainSync(() -> mViews.put(9, new WeakReference<>(null)));
    assertNull(onMain(() -> mHost.getView()));
    assertFalse(mViews.containsKey(9));
  }

  @Test
  public void streamsFramesToTheLeaseAndResendsRejectedFrames() throws Exception {
    register(7, new Rect(0, 0, 64, 32));
    send(request("start", "lease"));
    ScreencastAck ack = ackOf((ScreencastSession) session());

    assertTrue(awaitFrame(ack));
    int frame = pendingFrame(ack);
    // An acknowledgement for an older stream must not release the pending frame.
    send(request("ack", "lease").put("streamId", streamId() + 1).put("frameId", frame));
    assertEquals(frame, pendingFrame(ack));

    // A frame the host rejected is resent in full.
    send(request("ack", "lease")
             .put("streamId", streamId())
             .put("frameId", frame)
             .put("applied", false));
    // The retry may already be pending by the time the test thread observes the ACK.
    assertNotEquals(frame, pendingFrame(ack));
    assertTrue(awaitFrame(ack));
    int retry = pendingFrame(ack);
    assertNotEquals(frame, retry);

    // Once applied, identical frames are not sent again.
    send(request("ack", "lease").put("frameId", retry));
    assertFalse(onMain(ack::isPending));
    Thread.sleep(600);
    assertFalse(onMain(ack::isPending));
  }

  private static JSONObject request(String method, String token) throws JSONException {
    return new JSONObject().put("method", method).put("token", token);
  }

  private void send(JSONObject request) {
    mHost.onMessage(CHANNEL, -1, request.toString());
    // Commands are handled on the main thread.
    drain();
  }

  private void drain() {
    mInstrumentation.runOnMainSync(() -> {});
  }

  private <T> T onMain(Callable<T> task) throws Exception {
    AtomicReference<T> result = new AtomicReference<>();
    AtomicReference<Exception> failure = new AtomicReference<>();
    mInstrumentation.runOnMainSync(() -> {
      try {
        result.set(task.call());
      } catch (Exception error) {
        failure.set(error);
      }
    });
    if (failure.get() != null) {
      throw failure.get();
    }
    return result.get();
  }

  private Object session() throws Exception {
    return read("mSession");
  }

  private int streamId() throws Exception {
    return (int) read("mStreamId");
  }

  private long revision() throws Exception {
    return onMain(() -> mHost.getRevision());
  }

  private JSONArray cards() throws Exception {
    return (JSONArray) read("mCards");
  }

  private Object read(String name) throws Exception {
    return field(name).get(mHost);
  }

  private static Field field(String name) throws Exception {
    Field field = HostScreencast.class.getDeclaredField(name);
    field.setAccessible(true);
    return field;
  }

  private static ScreencastAck ackOf(ScreencastSession session) throws Exception {
    Field field = ScreencastSession.class.getDeclaredField("mAck");
    field.setAccessible(true);
    return (ScreencastAck) field.get(session);
  }

  /** Waits for the session to deliver a frame, which leaves it awaiting an ACK. */
  private boolean awaitFrame(ScreencastAck ack) throws Exception {
    long deadline = SystemClock.uptimeMillis() + 10_000;
    while (SystemClock.uptimeMillis() < deadline) {
      if (onMain(ack::isPending)) {
        return true;
      }
      Thread.sleep(50);
    }
    return false;
  }

  private int pendingFrame(ScreencastAck ack) throws Exception {
    Field field = ScreencastAck.class.getDeclaredField("mPending");
    field.setAccessible(true);
    return onMain(() -> field.getInt(ack));
  }

  private PreviewCard register(int sessionId, Rect visible) {
    Context context = mInstrumentation.getTargetContext();
    AtomicReference<PreviewCard> card = new AtomicReference<>();
    mInstrumentation.runOnMainSync(() -> {
      PreviewCard created = new PreviewCard(context, visible);
      mWindowCards.add(created);
      card.set(created);
      mViews.put(sessionId, new WeakReference<>(created));
    });
    return card.get();
  }

  /** A LynxView that reports a window attachment and focus without a real window. */
  private static final class PreviewCard extends LynxView {
    private final Rect mVisible = new Rect();
    private boolean mAttached = true;

    PreviewCard(Context context, Rect visible) {
      super(context);
      mVisible.set(visible);
      layout(0, 0, visible.width(), visible.height());
    }

    void setVisible(Rect visible) {
      mVisible.set(visible);
      layout(0, 0, visible.width(), visible.height());
    }

    void detach() {
      mAttached = false;
    }

    @Override
    public boolean isAttachedToWindow() {
      return mAttached;
    }

    @Override
    public boolean hasWindowFocus() {
      return mAttached;
    }

    @Override
    public boolean isShown() {
      return mAttached;
    }

    @Override
    public boolean getGlobalVisibleRect(Rect rect, Point globalOffset) {
      rect.set(mVisible);
      return true;
    }

    @Override
    public void draw(Canvas canvas) {
      canvas.drawColor(Color.GREEN);
    }
  }
}
