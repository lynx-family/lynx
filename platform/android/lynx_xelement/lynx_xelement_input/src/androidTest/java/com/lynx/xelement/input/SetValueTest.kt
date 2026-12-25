// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

package com.lynx.xelement.input

import android.app.Application
import android.text.InputFilter
import android.view.inputmethod.EditorInfo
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
                fun checkInput(value: String, source: String) {
                    val detail = events.single { it.name == "input" }.eventParams()
                    assertEquals(value, detail["value"])
                    assertEquals(source, detail["source"])
                    assertEquals(if (source == "paste") "paste" else "normal", detail["inputType"])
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
                checkInput("abc", "programmatic")
                assertEquals(1, events.first().eventParams()["selectionStart"])
                write("abcde", 2)
                assertEquals(listOf("selection"), events.map { it.name })
                write("abc", 2)
                assertTrue(events.isEmpty())
                write("", 0)
                checkInput("", "programmatic")
                write("", 0)
                assertTrue(events.isEmpty())
                view.editableText.append("a")
                checkInput("a", "user")
                events.clear()
                view.mPasting = true
                view.editableText.append("b")
                view.editableText.append("c")
                view.mPasting = false
                assertEquals(listOf("paste", "paste"), events.filter { it.name == "input" }
                    .map { it.eventParams()["source"] })
                events.clear()
                view.editableText.delete(1, 3)
                checkInput("a", "user")
                view.mPasting = true
                write("abcd", 4)
                view.mPasting = false
                checkInput("abc", "programmatic")
                assertEquals(3, view.selectionStart)
                events.clear()
                view.editableText.replace(0, 3, "abc")
                assertTrue(events.none { it.name == "input" })
                // A surrogate pair cannot fit in the single selected UTF-16 slot.
                view.mPasting = true
                view.editableText.replace(1, 2, "\uD83D\uDE00")
                view.mPasting = false
                assertEquals("abc", view.text.toString())
                assertTrue(events.none { it.name == "input" })
                input.setIsReadOnly(true)
                write("xyz", 1)
                checkInput("xyz", "programmatic")
                events.clear()
                view.editableText.delete(0, 1)
                assertTrue(events.none { it.name == "input" })
                input.setIsReadOnly(false)
                input.setInputFilter("[0-9]")
                write("a12", 3)
                checkInput("12", "programmatic")
                write("b12", 2)
                assertTrue(events.none { it.name == "input" })
                view.setSelection(0, 2)
                view.editableText.replace(0, 2, "x")
                assertEquals("12", view.text.toString())
                assertEquals(0, view.selectionStart)
                assertEquals(2, view.selectionEnd)
                view.performPaste {
                    view.editableText.replace(0, 2, "xyz")
                    true
                }
                assertEquals("12", view.text.toString())
                assertTrue(events.none { it.name == "input" })
                view.mPasting = true
                view.editableText.replace(1, 2, "a23")
                view.mPasting = false
                checkInput("123", "paste")
                events.clear()
                fun pasteItems(first: String, second: String) {
                    view.setSelection(1, 2)
                    view.performPaste {
                        // Android replaces with the first item, then inserts the separator and next item.
                        view.setSelection(2)
                        view.editableText.replace(1, 2, first)
                        view.editableText.insert(view.selectionEnd, "\n")
                        view.editableText.insert(view.selectionEnd, second)
                        true
                    }
                }
                pasteItems("a", "5")
                checkInput("153", "paste")
                assertEquals(2, view.selectionStart)
                assertEquals(2, view.selectionEnd)
                events.clear()
                view.editableText.delete(1, 2)
                checkInput("13", "user")
                if (input is LynxUITextArea) {
                    input.setInputFilter("[0-9\\n]")
                    input.setConfirmType("done")
                    input.setConfirmEnter(false)
                    input.afterPropsUpdated(null)
                    events.clear()
                    pasteItems("a", "\n")
                    checkInput("1\n", "paste")
                    input.setConfirmEnter(true)
                }
                input.setInputFilter(null)
                write("", 0)
                events.clear()
                val connection = checkNotNull(view.onCreateInputConnection(EditorInfo()))
                connection.setComposingText("ab", 1)
                connection.commitText("ab", 1)
                assertEquals(listOf(true, false), events.filter { it.name == "input" }
                    .map { it.eventParams()["isComposing"] })

                fun checkRejectedReplacement(text: String) {
                    write("123", 3)
                    view.setSelection(1, 2)
                    events.clear()
                    connection.commitText(text, 1)
                    assertEquals("123", view.text.toString())
                    assertEquals(1, view.selectionStart)
                    assertEquals(2, view.selectionEnd)
                    assertTrue(events.none { it.name == "input" })
                    connection.commitText("", 1)
                    checkInput("13", "user")
                }
                checkRejectedReplacement("\uD83D\uDE00")
                if (input is LynxUITextArea) {
                    input.setMaxLines(1)
                    input.afterPropsUpdated(null)
                    checkRejectedReplacement("\n")
                }
                input.setInputType("number")
                write("123", 3)
                events.clear()
                view.mPasting = true
                view.editableText.replace(1, 2, "xyz")
                assertEquals("123", view.text.toString())
                assertTrue(events.none { it.name == "input" })
                view.editableText.replace(1, 2, "x4")
                view.mPasting = false
                checkInput("143", "paste")
                input.destroy()
            }
        }
    }
}
