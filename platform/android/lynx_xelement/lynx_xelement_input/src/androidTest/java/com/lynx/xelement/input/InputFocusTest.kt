// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

package com.lynx.xelement.input

import android.app.Activity
import android.app.Application
import android.os.Build
import android.view.WindowInsets
import android.view.WindowManager
import androidx.test.core.app.ActivityScenario
import androidx.test.ext.junit.runners.AndroidJUnit4
import androidx.test.filters.SdkSuppress
import androidx.test.platform.app.InstrumentationRegistry
import com.lynx.react.bridge.Callback
import com.lynx.react.bridge.JavaOnlyMap
import com.lynx.tasm.EventEmitter
import com.lynx.tasm.LynxEnv
import com.lynx.tasm.behavior.LynxContext
import com.lynx.tasm.behavior.LynxUIMethodConstants
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Test
import org.junit.runner.RunWith
import org.mockito.Mockito.mock

class InputFocusTestActivity : Activity()

@RunWith(AndroidJUnit4::class)
class InputFocusTest {
    private val instrumentation = InstrumentationRegistry.getInstrumentation()

    @Before
    fun initializeLynx() {
        instrumentation.runOnMainSync {
            LynxEnv.inst().init(
                instrumentation.targetContext.applicationContext as Application,
                null, null, null, null
            )
        }
    }

    private fun input(activity: Activity, showSystemKeyboard: Boolean = false): LynxUIInput {
        val context = object : LynxContext(activity, activity.resources.displayMetrics) {
            override fun handleException(e: Exception) {
                throw e
            }
        }
        context.setLynxUIOwner(null)
        context.eventEmitter = mock(EventEmitter::class.java)
        return LynxUIInput(context).apply {
            setInputType(LynxUIBaseInput.TYPE_TEXT)
            // Exercise focus scheduling independently of installed keyboard availability.
            if (!showSystemKeyboard) {
                setShowSoftInputOnFocus(false)
            }
        }
    }

    @Test
    fun numericKeyboardSpacingMatchesPx() {
        ActivityScenario.launch(InputFocusTestActivity::class.java).use { scenario ->
            scenario.onActivity { activity ->
                val input = input(activity)
                val spacing = LynxUIBaseInput::class.java
                    .getDeclaredField("mAvoidKeyboardSpacingInLynxView").apply { isAccessible = true }
                val props = JavaOnlyMap()
                fun applySpacing(): Float {
                    input.setAvoidKeyboardSpacing(props.getDynamic("avoid-keyboard-spacing"))
                    return spacing.getFloat(input)
                }

                props.putString("avoid-keyboard-spacing", "14px")
                val expected = applySpacing()
                assertTrue(expected > 0f)
                props.putInt("avoid-keyboard-spacing", 14)
                assertEquals(expected, applySpacing(), 0f)
                props.putLong("avoid-keyboard-spacing", 28L)
                assertEquals(expected * 2, applySpacing(), 0f)
                props.putDouble("avoid-keyboard-spacing", 3.5)
                assertEquals(expected / 4, applySpacing(), 0f)
                props.putNull("avoid-keyboard-spacing")
                assertEquals(0f, applySpacing(), 0f)
            }
        }
    }

    @Test
    @SdkSuppress(minSdkVersion = Build.VERSION_CODES.R)
    fun earlyFocusShowsSystemKeyboard() {
        val shown = CountDownLatch(1)
        val results = mutableListOf<Int>()
        ActivityScenario.launch(InputFocusTestActivity::class.java).use { scenario ->
            lateinit var input: LynxUIInput
            scenario.onActivity { activity ->
                input = input(activity, showSystemKeyboard = true)
                input.view.mHasDrawn = true
                activity.window.setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_ADJUST_NOTHING)
                activity.window.decorView.setOnApplyWindowInsetsListener { view, insets ->
                    if (insets.isVisible(WindowInsets.Type.ime())) {
                        shown.countDown()
                    }
                    view.onApplyWindowInsets(insets)
                }
                input.focus(null, Callback { args -> results.add(args[0] as Int) })
                activity.setContentView(input.view)
            }
            assertTrue("Early focus must show the system keyboard", shown.await(5, TimeUnit.SECONDS))
            scenario.onActivity {
                assertTrue(input.view.isFocused)
                assertEquals(listOf(LynxUIMethodConstants.SUCCESS), results)
                input.blur(null, null)
                input.destroy()
            }
        }
    }

    @Test
    fun focusBeforeAttachmentCompletesAfterWindowFocus() {
        ActivityScenario.launch(InputFocusTestActivity::class.java).use { scenario ->
            lateinit var input: LynxUIInput
            val results = mutableListOf<Int>()
            val completed = CountDownLatch(1)
            scenario.onActivity { activity ->
                input = input(activity)
                // A renderer draw must not be treated as native window attachment.
                input.view.mHasDrawn = true
                input.focus(null, Callback { args ->
                    results.add(args[0] as Int)
                    completed.countDown()
                })
                assertTrue(results.isEmpty())
                assertFalse(input.view.isFocused)
                activity.setContentView(input.view)
            }
            assertTrue("Focus must complete after attachment", completed.await(5, TimeUnit.SECONDS))
            scenario.onActivity {
                assertTrue(input.view.hasWindowFocus())
                assertTrue(input.view.isFocused)
                assertEquals(listOf(LynxUIMethodConstants.SUCCESS), results)
                assertNull(input.view.onWindowFocusChangedListener)
                input.destroy()
            }
        }
    }

    @Test
    fun focusInReadyWindowCompletesSynchronously() {
        ActivityScenario.launch(InputFocusTestActivity::class.java).use { scenario ->
            lateinit var input: LynxUIInput
            scenario.onActivity { activity ->
                input = input(activity)
                activity.setContentView(input.view)
            }
            instrumentation.waitForIdleSync()
            scenario.onActivity {
                assertTrue(input.view.hasWindowFocus())
                val results = mutableListOf<Int>()
                input.focus(null, Callback { args -> results.add(args[0] as Int) })
                assertEquals(listOf(LynxUIMethodConstants.SUCCESS), results)
                input.destroy()
            }
        }
    }

    @Test
    fun nonFocusableWindowRejectsFocusImmediately() {
        ActivityScenario.launch(InputFocusTestActivity::class.java).use { scenario ->
            scenario.onActivity { activity ->
                val input = input(activity)
                val results = mutableListOf<Int>()
                activity.window.addFlags(WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE)
                try {
                    input.focus(null, Callback { args -> results.add(args[0] as Int) })
                    assertEquals(listOf(LynxUIMethodConstants.UNKNOWN), results)
                    assertNull(input.view.onWindowFocusChangedListener)
                    assertFalse(input.view.isFocused)
                } finally {
                    activity.window.clearFlags(WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE)
                    input.destroy()
                }
            }
        }
    }

    @Test
    fun blurAndDestructionCancelPendingFocusBeforeAttachment() {
        ActivityScenario.launch(InputFocusTestActivity::class.java).use { scenario ->
            scenario.onActivity { activity ->
                val blurred = input(activity)
                val blurResults = mutableListOf<Int>()
                blurred.focus(null, Callback { args -> blurResults.add(args[0] as Int) })
                blurred.blur(null, null)
                assertEquals(listOf(LynxUIMethodConstants.UNKNOWN), blurResults)
                assertNull(blurred.view.onWindowFocusChangedListener)
                activity.setContentView(blurred.view)
                blurred.destroy()

                val destroyed = input(activity)
                val destroyResults = mutableListOf<Int>()
                destroyed.focus(null, Callback { args -> destroyResults.add(args[0] as Int) })
                destroyed.destroy()
                assertEquals(listOf(LynxUIMethodConstants.UNKNOWN), destroyResults)
                assertNull(destroyed.view.onWindowFocusChangedListener)
            }
        }
    }
}
