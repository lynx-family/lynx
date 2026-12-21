// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

package com.lynx.xelement.input

import android.app.Application
import android.text.InputFilter
import androidx.test.core.app.ActivityScenario
import androidx.test.ext.junit.runners.AndroidJUnit4
import androidx.test.platform.app.InstrumentationRegistry
import com.lynx.react.bridge.JavaOnlyMap
import com.lynx.tasm.EventEmitter
import com.lynx.tasm.LynxEnv
import com.lynx.tasm.behavior.LynxContext
import com.lynx.tasm.event.LynxCustomEvent
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import org.junit.runner.RunWith
import org.mockito.Mockito

@RunWith(AndroidJUnit4::class)
class SetValueTest {
    @Test
    fun input() = checkEdits { LynxUIInput(it) }

    @Test
    fun textarea() = checkEdits { LynxUITextArea(it) }

    private fun checkEdits(create: (LynxContext) -> LynxUIBaseInput) {
        val instrumentation = InstrumentationRegistry.getInstrumentation()
        instrumentation.runOnMainSync {
            LynxEnv.inst().init(
                instrumentation.targetContext.applicationContext as Application,
                null, null, null, null
            )
        }
        ActivityScenario.launch(InputFocusTestActivity::class.java).use { scenario ->
            scenario.onActivity { activity ->
                val context = object : LynxContext(activity, activity.resources.displayMetrics) {
                    override fun handleException(e: Exception) {
                        throw e
                    }
                }
                context.setLynxUIOwner(null)
                val events = mutableListOf<LynxCustomEvent>()
                val emitter = Mockito.mock(EventEmitter::class.java)
                Mockito.doAnswer { invocation ->
                    val event = invocation.getArgument<LynxCustomEvent>(0)
                    if (event.name == "input" || event.name == "selection") events.add(event)
                    null
                }.`when`(emitter).sendCustomEvent(Mockito.any(LynxCustomEvent::class.java))
                context.eventEmitter = emitter
                val input = create(context)
                input.setShowSoftInputOnFocus(false)
                activity.setContentView(input.view)
                val view = input.view
                assertTrue(view.requestFocus())
                input.maxLengthInputFilter = InputFilter.LengthFilter(3)
                input.setWidth(activity.resources.displayMetrics.widthPixels)
                input.afterPropsUpdated(null)
                events.clear()
                input.setDefaultValue("ab")
                assertTrue(events.isEmpty())

                fun write(value: String, cursor: Int? = null) {
                    events.clear()
                    val params = JavaOnlyMap()
                    params.putString("value", value)
                    if (cursor != null) params.putInt("cursor", cursor)
                    input.setValue(params, null)
                }
                fun checkInput(value: String) {
                    val detail = events.single { it.name == "input" }.eventParams()
                    assertEquals(value, detail["value"])
                    assertEquals("normal", detail["inputType"])
                }

                view.setSelection(0, 1)
                write("ab")
                assertTrue(events.isEmpty())
                assertEquals(0, view.selectionStart)
                assertEquals(1, view.selectionEnd)
                write("ab", 0)
                assertEquals(listOf("selection"), events.map { it.name })
                assertEquals(0, events.single().eventParams()["selectionStart"])
                assertEquals(0, events.single().eventParams()["selectionEnd"])

                write("abcd", 1)
                checkInput("abc")
                assertEquals(1, events.first().eventParams()["selectionStart"])
                write("abcde", 2)
                assertEquals(listOf("selection"), events.map { it.name })
                write("abc", 2)
                assertTrue(events.isEmpty())
                write("", 0)
                checkInput("")
                write("", 0)
                assertTrue(events.isEmpty())
                input.setInputFilter("[0-9]")
                write("a12", 3)
                checkInput("12")
                write("b12", 2)
                assertTrue(events.none { it.name == "input" })
                input.destroy()
            }
        }
    }
}
