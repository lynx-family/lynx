// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

package com.lynx.xelement.input

import android.annotation.SuppressLint
import android.content.Context
import android.graphics.Canvas
import android.text.SpannableStringBuilder
import android.util.AttributeSet
import android.view.MotionEvent
import android.view.inputmethod.EditorInfo
import android.view.inputmethod.InputConnection
import com.lynx.tasm.base.LLog
import com.lynx.tasm.behavior.render.IRendererHost
import com.lynx.tasm.behavior.render.PlatformRendererContext
import com.lynx.tasm.behavior.render.Renderer

const val LYNX_EDIT_TEXT_LIGHT_INPUT_MODE_UNDEFINED = -1

open class LynxEditText: androidx.appcompat.widget.AppCompatEditText, IRendererHost {

    companion object {
        private const val TAG = "LynxEditText"
    }

    var mPasting: Boolean = false;
    private var inputConnection: LynxInputConnectionWrapper? = null
    private var mCopyListener: CopyListener? = null
    private var isEditTextHasBeenServed: Boolean = false
    private var mAdjustInputMode = LYNX_EDIT_TEXT_LIGHT_INPUT_MODE_UNDEFINED
    private var mRenderer: Renderer? = null
    var mHasDrawn = false
    var onAttachedToWindowListener: OnAttachedListener? = null
    internal var onWindowFocusChangedListener: ((Boolean) -> Unit)? = null

    interface CopyListener {
        fun onCopy(): Boolean
    }

    interface OnAttachedListener {
        fun onAttachedToWindow(inputMode: Int)
    }

    constructor(context: Context): super(context) {
        init()
    }

    constructor(context: Context, attrs: AttributeSet): super(context, attrs) {
        init()
    }

    constructor(context: Context, attrs: AttributeSet, defStyleAttr: Int):
            super(context, attrs, defStyleAttr) {
        init()
    }

    private fun init() {
        inputConnection = LynxInputConnectionWrapper(null, true)
        if (inputConnection != null) {
            inputConnection!!.bindEditText(this)
        } else {
            LLog.w(TAG, "InputConnection failed to initialize")
        }
    }

    override fun createRenderer(platformRendererContext: PlatformRendererContext, sign: Int): Renderer {
        return Renderer(platformRendererContext, sign)
    }

    override fun setRenderer(renderer: Renderer) {
        mRenderer = renderer
    }

    override fun getRenderer(): Renderer? {
        return mRenderer
    }

    override fun getView(): android.view.View {
        return this
    }

    fun inputConnection(): LynxInputConnectionWrapper? {
        if (!isEditTextHasBeenServed) {
            /* Once the input gets the focus once, the target of the inputConnection will not be null.
             * Even if it's not a target that can be used to pull up the keyboard.
             */
            LLog.w(TAG, "InputConnection has not been initialized yet ")
            return null
        }
        return inputConnection
    }

    // refer to comment, setOnKeyListener is only useful for hardware keyboards.
    // google input method(English) dosent trigger that.
    override fun onCreateInputConnection(outAttrs: EditorInfo): InputConnection? {
        val ic = super.onCreateInputConnection(outAttrs) ?: return null
        try {
            inputConnection?.setTarget(ic)
        } catch (e: SecurityException) {
            return null
        }
        isEditTextHasBeenServed = true
        return inputConnection
    }

    fun setBackSpaceListener(backSpaceListener: LynxInputConnectionWrapper.BackspaceListener?) {
        inputConnection?.setBackspaceListener(backSpaceListener)
    }

    fun removeBackSpaceListener() {
        inputConnection?.removeBackspaceListener()
    }

    fun setCopyListener(copyListener: CopyListener) {
        mCopyListener = copyListener
    }

    fun removeCopyListener() {
        mCopyListener = null
    }

    private var rejectedPaste: SpannableStringBuilder? = null

    internal fun rejectPaste(dest: CharSequence, start: Int, end: Int): CharSequence {
        rejectedPaste = SpannableStringBuilder()
        return dest.subSequence(start, end)
    }

    // Android replaces the selection with the first clip item, then inserts a newline
    // and each subsequent item. If the first item was rejected, the rest must still
    // replace the original selection, with its full length budget.
    internal fun deferPasteIfRejected(source: CharSequence, start: Int, end: Int): Boolean {
        val pending = rejectedPaste ?: return false
        pending.append(source, start, end)
        return true
    }

    internal fun performPaste(paste: () -> Boolean): Boolean {
        val start = selectionStart
        val end = selectionEnd
        mPasting = true
        try {
            val handled = paste()
            val pending = rejectedPaste
            if (pending != null && start in 0..length() && end in 0..length()) {
                // Skip only Android's separator. The next item can itself be a newline.
                val offset = if (pending.startsWith("\n")) 1 else 0
                if (pending.length > offset) {
                    rejectedPaste = null
                    editableText.replace(minOf(start, end), maxOf(start, end), pending, offset, pending.length)
                }
                if (rejectedPaste != null) setSelection(start, end)
            }
            return handled
        } finally {
            mPasting = false
            rejectedPaste = null
        }
    }

    override fun onTextContextMenuItem(id: Int): Boolean {
        when (id) {
            android.R.id.copy -> {
                return if (mCopyListener != null) {
                    mCopyListener!!.onCopy()
                } else {
                    super.onTextContextMenuItem(id)
                }
            }
            android.R.id.paste, android.R.id.pasteAsPlainText -> {
                return performPaste { super.onTextContextMenuItem(id) }
            }
            else -> return super.onTextContextMenuItem(id)
        }
    }

    override fun onAttachedToWindow() {
        super.onAttachedToWindow()
        isCursorVisible = true

        if (mAdjustInputMode != LYNX_EDIT_TEXT_LIGHT_INPUT_MODE_UNDEFINED) {
            onAttachedToWindowListener?.onAttachedToWindow(mAdjustInputMode)
        }
    }

    open fun updateInputMode(inputMode: Int) {
        mAdjustInputMode = inputMode
    }

    override fun onWindowFocusChanged(hasWindowFocus: Boolean) {
        super.onWindowFocusChanged(hasWindowFocus)
        onWindowFocusChangedListener?.invoke(hasWindowFocus)
    }

    override fun onLayout(changed: Boolean, left: Int, top: Int, right: Int, bottom: Int) {
        mRenderer?.let {
            it.uiHost?.measure()
        }
        super.onLayout(changed, left, top, right, bottom)
    }

    override fun onDraw(canvas: Canvas) {
        mRenderer?.let {
            it.onDraw(canvas)
            it.beforeDrawHost(canvas)
        }
        super.onDraw(canvas)
        mHasDrawn = true
    }

    override fun dispatchDraw(canvas: Canvas) {
        super.dispatchDraw(canvas)
        mRenderer?.afterDispatchDraw(canvas)
    }
}
