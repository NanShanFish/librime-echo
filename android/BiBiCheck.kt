package com.osfans.trime.echo

import android.app.Activity
import android.app.Instrumentation
import android.content.Context
import android.os.Bundle
import android.os.SystemClock
import android.text.InputType
import android.view.ContextThemeWrapper
import android.view.KeyEvent
import android.view.MotionEvent
import android.view.View
import android.view.ViewGroup
import android.view.inputmethod.BaseInputConnection
import android.view.inputmethod.EditorInfo
import android.widget.PopupWindow
import androidx.core.view.descendants
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.setViewTreeLifecycleOwner
import androidx.recyclerview.widget.RecyclerView
import com.osfans.trime.R
import com.osfans.trime.core.Rime
import com.osfans.trime.core.RimeMessage
import com.osfans.trime.daemon.RimeDaemon
import com.osfans.trime.daemon.RimeSession
import com.osfans.trime.data.base.DataManager
import com.osfans.trime.data.theme.KeyActionManager
import com.osfans.trime.data.theme.ThemeManager
import com.osfans.trime.data.theme.model.ToolBar
import com.osfans.trime.ime.bar.InputBarDelegate
import com.osfans.trime.ime.bar.ui.ToolButton
import com.osfans.trime.ime.clipboard.ClipboardWindow
import com.osfans.trime.ime.candidates.CandidateViewHolder
import com.osfans.trime.ime.composition.PreeditDelegate
import com.osfans.trime.ime.core.InputView
import com.osfans.trime.ime.core.TouchEventReceiverWindow
import com.osfans.trime.ime.dependency.InputDependencyManager
import com.osfans.trime.ime.core.TrimeInputMethodService
import com.osfans.trime.ime.keyboard.KeyBehavior
import com.osfans.trime.ime.keyboard.KeyboardSwitcher
import com.osfans.trime.ime.keyboard.KeyboardView
import com.osfans.trime.ime.keyboard.KeyboardWindow
import com.osfans.trime.ime.switches.SwitchOptionWindow
import com.osfans.trime.ime.symbol.LiquidWindow
import com.osfans.trime.ime.window.BoardWindowManager
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.coroutineScope
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.withContext
import kotlinx.coroutines.withTimeout
import org.kodein.di.direct
import org.kodein.di.instance

/** Debug only. An isolated, never system-bound service and a local editable. */
class BiBiCheck : Instrumentation() {
    private var checkDeploy = false
    private var checkToolbar = false
    private var checkLearning = false
    private var checkExtras = false

    override fun onCreate(arguments: Bundle?) {
        super.onCreate(arguments)
        checkDeploy = arguments?.getString("checkDeploy") == "1"
        checkToolbar = arguments?.getString("checkToolbar") == "1"
        checkLearning = arguments?.getString("checkLearning") == "1"
        checkExtras = arguments?.getString("checkExtras") == "1"
        start()
    }

    // Opt in only for a disposable deployment. Never replace an existing customization.
    private suspend fun exerciseDeploy(session: RimeSession, out: Bundle) {
        val custom = DataManager.userDataDir.resolve("echo_flypy.custom.yaml")
        val patch = "patch:\n  echo/max_candidates: 2\n"
        suspend fun reload(count: Int) = session.runOnReady {
            out.putString("step", "redeploy $count")
            deploy()
            while (selectedSchemaId().let { it.isBlank() || it == ".default" }) delay(100)
            check(selectSchema("echo_flypy"))
            setRuntimeOption("ascii_mode", false)
            for (c in "gsmbdeqrli") check(processKey(c.code))
            val rows = getCandidates(0, 12)
            check(rows.size == count && rows.first().text == "公民的权利") { "Expected $count, got ${rows.size}" }
            clearComposition()
        }
        check(custom.createNewFile()) { "Refusing to touch existing custom YAML" }
        try {
            custom.writeText(patch)
            reload(2)
        } finally {
            check(custom.readText() == patch && custom.delete()) { "Unexpected external custom YAML change" }
        }
        reload(12)
        out.putString("yaml", "same APK, default 12 -> custom 2 -> restored 12: OK")
    }

    private class LocalEditor(base: Context) : TrimeInputMethodService() {
        val field = EditorInfo().apply { inputType = InputType.TYPE_CLASS_TEXT }
        init { attachBaseContext(ContextThemeWrapper(base, android.R.style.Theme_Material_Light)) }
        val editor = BaseInputConnection(View(base), true)
        override fun getCurrentInputConnection() = editor
        override fun getCurrentInputEditorInfo() = field
        override fun isInputViewShown() = true
    }

    // Opt-in integration test. Deploy a unique disposable userdb; only enable
    // the editor after verifying the compiled schema points at our test name.
    @Suppress("UNCHECKED_CAST")
    private suspend fun exerciseLearning(session: RimeSession, out: Bundle) = coroutineScope {
        val root = DataManager.userDataDir
        val custom = root.resolve("echo_flypy.custom.yaml")
        val name = "echo_probe_${SystemClock.elapsedRealtimeNanos()}"
        val db = root.resolve("$name.userdb")
        val patch = "patch:\n  echo/user_dict: $name\n  echo/enable_user_dict: true\n"
        val service = LocalEditor(targetContext)
        val cls = TrimeInputMethodService::class.java
        fun field(name: String) = cls.getDeclaredField(name).apply { isAccessible = true }
        field("rime").set(service, session)
        val queue = field("jobs").get(service) as Channel<Job>
        val worker = launch { for (job in queue) job.join() }
        suspend fun editor(allow: Boolean, variation: Int = 0) {
            val info = EditorInfo().apply {
                inputType = InputType.TYPE_CLASS_TEXT or variation
                imeOptions = if (allow) 0 else EditorInfo.IME_FLAG_NO_PERSONALIZED_LEARNING
            }
            service.onStartInput(info, true)
            val ready = CompletableDeferred<Unit>()
            service.postRimeJob { ready.complete(Unit) }
            ready.await()
        }
        suspend fun reload(expected: String) = session.runOnReady {
            out.putString("step", "deploy $expected")
            deploy()
            while (selectedSchemaId().let { it.isBlank() || it == ".default" }) delay(100)
            check(selectSchema("echo_flypy"))
            setRuntimeOption("ascii_mode", false)
            val yaml = root.resolve("build/echo_flypy.schema.yaml").readLines().map { it.trim() }
            check("user_dict: $expected" in yaml && "enable_user_dict: ${expected == name}" in yaml) { "Unexpected userdb configuration" }
        }
        suspend fun first(text: String) = session.runOnReady {
            for (c in "tayzqrli") check(processKey(c.code))
            check(getCandidates(0, 1).first().text == text) { "Expected $text" }
        }
        check(!db.exists() && custom.createNewFile()) { "Refusing to overwrite test data or customization" }
        try {
            custom.writeText(patch)
            reload(name)
            out.putString("step", "learn correction")
            editor(true)
            first("他有权利")
            session.runOnReady {
                for (c in "/be/sl ") check(processKey(c.code))
                check(getRawInput().isEmpty())
                check(selectSchema("luna_pinyin") && selectSchema("echo_flypy"))
                setRuntimeOption("ascii_mode", false)
            }
            check(db.resolve("ECHO-OWNER-v1").readText() == name)
            out.putString("step", "recall after scheme reopen")
            first("她有权力")
            session.runOnReady { check(getCandidates(0, 2)[1].text == "他有权利") }
            out.putString("step", "private editor")
            for ((allow, variation) in listOf(false to 0, true to InputType.TYPE_TEXT_VARIATION_PASSWORD)) {
                editor(allow, variation)
                first("他有权利")
                session.runOnReady { check(selectCandidate(1, true)) }
            }
            editor(true)
            first("她有权力")
            out.putString("step", "selection and forget")
            session.runOnReady {
                check(deleteCandidate(0, true))
                check(getCandidates(0, 1).first().text == "他有权利")
                val picked = getCandidates(0, 2)[1].text
                check(selectCandidate(1, true))
                for (c in "tayzqrli") check(processKey(c.code))
                check(getCandidates(0, 1).first().text == picked)
                clearComposition()
            }
            out.putString("learning", "isolated Rime DB, /be/sl, reopen, model second, no-learning/password, forget, selection: OK")
        } finally {
            worker.cancel()
            Rime.setEchoEditorAllowed(false)
            val step = out.getString("step")
            check(custom.readText() == patch && custom.delete())
            reload("echo")
            if (db.exists()) check(db.resolve("ECHO-OWNER-v1").readText() == name && db.deleteRecursively())
            out.putString("step", step)
            out.putString("restored", "default schema restored, disposable DB removed: OK")
        }
    }

    private fun View.board(): KeyboardView? {
        if (this is KeyboardView) return this
        if (this is ViewGroup) for (i in 0 until childCount) getChildAt(i).board()?.let { return it }
        return null
    }

    private fun InputView.relayout() {
        requestLayout()
        measure(View.MeasureSpec.makeMeasureSpec(1080, View.MeasureSpec.EXACTLY),
            View.MeasureSpec.makeMeasureSpec(2300, View.MeasureSpec.EXACTLY))
        layout(0, 0, measuredWidth, measuredHeight)
    }

    private fun InputView.press(c: Char) {
        relayout()
        val code = when (c) {
            '/' -> KeyEvent.KEYCODE_SLASH
            ' ' -> KeyEvent.KEYCODE_SPACE
            '\n' -> KeyEvent.KEYCODE_ENTER
            else -> KeyEvent.KEYCODE_A + (c - 'a')
        }
        val keyboard = KeyboardSwitcher.currentKeyboard
        val index = keyboard.keys.indexOfFirst {
            // 万象虎 changes the 123 key to a text action during composition.
            val action = it.getAction(KeyBehavior.CLICK)
            action?.code == code || (c == '/' && action?.getText(keyboard) == "/")
        }
        check(index >= 0) { "No key for $c" }
        checkNotNull(board()?.getChildAt(index)).tap()
    }

    private fun InputView.backslash() {
        relayout()
        val keys = KeyboardSwitcher.currentKeyboard.keys
        val index = keys.indexOfFirst { it.getAction(KeyBehavior.CLICK)?.code == KeyEvent.KEYCODE_N }
        check(index >= 0)
        checkNotNull(board()?.getChildAt(index)).tap(swipe = true)
    }

    private fun InputView.swipeDigit(digit: Int) {
        relayout()
        val keys = KeyboardSwitcher.currentKeyboard.keys
        val index = keys.indexOfFirst { it.getAction(KeyBehavior.CLICK)?.code ==
            (if (digit == 1) KeyEvent.KEYCODE_Q else KeyEvent.KEYCODE_W) }
        check(index >= 0 && keys[index].getAction(KeyBehavior.SWIPE_UP)?.code == KeyEvent.KEYCODE_0 + digit)
        checkNotNull(board()?.getChildAt(index)).tap(swipe = true)
    }

    private fun View.tap(swipe: Boolean = false) {
        check(width > 0 && height > 0)
        val time = SystemClock.uptimeMillis()
        val actions = if (swipe) listOf(MotionEvent.ACTION_DOWN, MotionEvent.ACTION_MOVE, MotionEvent.ACTION_UP)
            else listOf(MotionEvent.ACTION_DOWN, MotionEvent.ACTION_UP)
        for ((i, action) in actions.withIndex()) {
            val y = height / 2f - if (swipe && i > 0) 360f else 0f
            val event = MotionEvent.obtain(time, time + i, action, width / 2f, y, 0)
            try { check(dispatchTouchEvent(event)) } finally { event.recycle() }
        }
    }

    // Opt-in: exercise the installed theme, not replacement buttons or a mock listener.
    private suspend fun InputView.exerciseToolbar(session: RimeSession, out: Bundle) {
        check(ThemeManager.activeTheme.name == "万象虎")
        val di = InputDependencyManager.getInstance().di.direct
        val bar = di.instance<InputBarDelegate>().view
        val manager = di.instance<BoardWindowManager>()
        val config = ToolButton::class.java.getDeclaredField("config").apply { isAccessible = true }
        val current = BoardWindowManager::class.java.getDeclaredField("currentWindow").apply { isAccessible = true }
        fun tapAction(id: String, code: Int) {
            out.putString("step", "toolbar $id")
            relayout()
            check(KeyActionManager.getAction(id).code == code)
            bar.descendants.filterIsInstance<ToolButton>().single { (config.get(it) as ToolBar.Button).action == id }.tap()
        }
        for ((id, option) in listOf("Mode_switch" to "ascii_mode", "Zenkaku_Hankaku" to "full_shape")) {
            val before = session.runOnReady { getRuntimeOption(option) }
            try {
                for (expected in listOf(!before, before)) {
                    tapAction(id, KeyEvent.KEYCODE_SWITCH_CHARSET)
                    withTimeout(1500) {
                        while (session.runOnReady { getRuntimeOption(option) } != expected) delay(15)
                    }
                }
            } finally {
                session.runOnReady { setRuntimeOption(option, before) }
            }
        }
        for ((id, target) in listOf(
            "Options_menu" to SwitchOptionWindow::class.java,
            "liquid_keyboard_emoji" to LiquidWindow::class.java,
            "liquid_keyboard_clipboard" to ClipboardWindow::class.java,
        )) {
            tapAction(id, KeyEvent.KEYCODE_FUNCTION)
            check(target.isInstance(current.get(manager))) { "Wrong window: $id" }
            manager.attachWindow(KeyboardWindow)
        }
        check(KeyActionManager.getAction("Hide").code == KeyEvent.KEYCODE_BACK)
        check(KeyActionManager.getAction("kb_edit").code == KeyEvent.KEYCODE_EISU)
        out.putString("toolbar", "万象虎: menu, emoji, clipboard windows; ascii and full_shape on/off: OK")
    }

    @Suppress("UNCHECKED_CAST")
    private suspend fun exercise(session: RimeSession, out: Bundle) = coroutineScope {
        // Bind only the real job queue and response handler. Do not call the OS service's
        // onCreate, start a microphone/clipboard bridge, or require production test hooks.
        val service = LocalEditor(targetContext)
        val cls = TrimeInputMethodService::class.java
        fun field(name: String) = cls.getDeclaredField(name).apply { isAccessible = true }
        field("rime").set(service, session)
        val queue = field("jobs").get(service) as Channel<Job>
        val handle = cls.getDeclaredMethod("handleRimeMessage", RimeMessage::class.java).apply { isAccessible = true }
        service.lifecycle.currentState = Lifecycle.State.STARTED
        val worker = launch { for (job in queue) job.join() }
        val events = launch { session.run { messageFlow }.collect { handle.invoke(service, it) } }
        val input = InputView(service, session, ThemeManager.activeTheme)
        try {
            // The detached preedit has no OS window token. Stub only its transparent
            // cursor touch overlay; leave rendering and candidate delivery intact.
            val preedit = InputDependencyManager.getInstance().di.direct.instance<PreeditDelegate>()
            val overlay = PreeditDelegate::class.java.getDeclaredField("touchEventReceiverWindow")
                .apply { isAccessible = true }.get(preedit)
            TouchEventReceiverWindow::class.java.getDeclaredField("window").apply { isAccessible = true }
                .set(overlay, object : PopupWindow(targetContext) {
                    override fun showAtLocation(parent: View, gravity: Int, x: Int, y: Int) = Unit
                })
            input.setViewTreeLifecycleOwner(service)
            input.handleMessages = true
            input.startInput(service.field)
            delay(200)
            if (checkToolbar) input.exerciseToolbar(session, out)
            val editable = checkNotNull(service.editor.editable)
            var committed = ""
            suspend fun type(keys: String) {
                var raw = session.runOnReady { getRawInput() }
                for (key in keys) {
                    raw += key
                    out.putString("step", "key $raw")
                    input.press(key)
                    withTimeout(2500) {
                        while (session.runOnReady { getRawInput() } != raw) delay(15)
                    }
                }
            }
            suspend fun draft(base: String, expected: String) {
                out.putString("step", "locked $expected")
                withTimeout(2500) {
                    while (session.runOnReady { getRawInput() } != base) delay(15)
                }
                check(session.runOnReady { getCandidates(0, 1).first().text } == expected)
                val start = BaseInputConnection.getComposingSpanStart(editable)
                check((if (start < 0) editable.toString() else editable.substring(0, start)) == committed)
            }
            suspend fun tapFirst(base: String, expected: String) {
                out.putString("step", "compact tap $expected")
                val list = input.findViewById<RecyclerView>(R.id.candidate_view)
                withTimeout(3000) {
                    while (true) {
                        delay(30)
                        input.relayout()
                        val item = list?.findViewHolderForAdapterPosition(0) as? CandidateViewHolder
                        if (item?.text == expected) {
                            check(item.comment.isEmpty()) { "Unexpected repair label" }
                            check(item.itemView.performClick())
                            break
                        }
                    }
                }
                draft(base, expected)
            }
            suspend fun commitWith(key: Char, text: String) {
                out.putString("step", "${if (key == ' ') "space" else "enter"} $text")
                input.press(key)
                committed += text
                withTimeout(2500) {
                    while (editable.toString() != committed || BaseInputConnection.getComposingSpanStart(editable) >= 0 ||
                        session.runOnReady { getRawInput().isNotEmpty() }) delay(15)
                }
            }
            suspend fun shown(expected: String) {
                out.putString("step", "preedit $expected")
                withTimeout(2500) {
                    while (preedit.ui.preedit.text.toString().replace("‸", "") != expected) delay(15)
                }
                check(session.runOnReady { getRawInput() } == expected.replace("'", ""))
            }
            if (checkToolbar) {
                type("n")
                shown("n")
                check(session.runOnReady { getCandidates(0, 12).any { it.text == "你" } })
                type("i")
                draft("ni", "你")
                type("h")
                shown("ni'h")
                draft("nih", "你好")
                val list = input.findViewById<RecyclerView>(R.id.candidate_view)
                withTimeout(2500) {
                    while (true) {
                        delay(25)
                        input.relayout()
                        val item = list?.findViewHolderForAdapterPosition(0) as? CandidateViewHolder
                        if (item?.text == "你好" && item.comment.isEmpty()) break
                    }
                }
                commitWith(' ', "你好")
                type("nihc")
                shown("ni'hc")
                // Tap after h, not after c. The displayed apostrophe is not a raw key.
                out.putString("step", "preedit caret")
                input.relayout()
                val bar = preedit.ui.preedit
                val x = bar.totalPaddingLeft + bar.layout.getPrimaryHorizontal(4)
                val y = bar.height * .5f
                check(bar.getOffsetForPosition(x, y) == 4)
                val time = SystemClock.uptimeMillis()
                for (action in listOf(MotionEvent.ACTION_DOWN, MotionEvent.ACTION_UP)) {
                    val event = MotionEvent.obtain(time, time, action, x, y, 0)
                    try { check(bar.dispatchTouchEvent(event)) } finally { event.recycle() }
                }
                withTimeout(2500) {
                    while (session.runOnReady { compositionCached.cursorPos } != 3) delay(15)
                }
                shown("ni'hc")
                commitWith('\n', "nihc")
                out.putString("pairs", "n, ni, ni'h -> compact 你好 + space; ni'hc offset 4 -> raw 3, Enter nihc: OK")
            }
            if (checkExtras) {
                // Use a disposable test file only, never commit personal examples or print candidates.
                val root = DataManager.userDataDir
                val schema = root.resolve("build/echo_flypy.schema.yaml").readLines().map { it.trim() }
                check("enable_user_dict: false" in schema && "shortcuts: true" in schema)
                val source = root.resolve("echo_extra/shortcuts.txt")
                val fixture = "合成示例\t\\home\t100\n" + (1..12).joinToString("") { "示例$it\t\\zztest\t1\n" }
                check(source.length() < 512 && source.readText() == fixture)
                out.putString("step", "emoji after Chinese")
                type("nihc")
                val list = input.findViewById<RecyclerView>(R.id.candidate_view)
                withTimeout(3000) {
                    while (true) {
                        delay(30)
                        input.relayout()
                        val second = list?.findViewHolderForAdapterPosition(1) as? CandidateViewHolder
                        if (second?.text == "👋") {
                            check(second.comment.isEmpty() && second.itemView.performClick())
                            break
                        }
                    }
                }
                committed += "👋"
                withTimeout(2500) {
                    while (editable.toString() != committed || session.runOnReady { getRawInput().isNotEmpty() }) delay(15)
                }
                out.putString("emoji", "nihc compact candidate 2 -> editor: OK")
                suspend fun editor(variation: Int, options: Int = 0) {
                    service.onStartInput(EditorInfo().apply {
                        inputType = InputType.TYPE_CLASS_TEXT or variation
                        imeOptions = options
                    }, true)
                    val ready = CompletableDeferred<Unit>()
                    service.postRimeJob { ready.complete(Unit) }
                    ready.await()
                }
                out.putString("step", "protected editor")
                for ((variation, flags) in listOf(InputType.TYPE_TEXT_VARIATION_PASSWORD to 0,
                    0 to EditorInfo.IME_FLAG_NO_PERSONALIZED_LEARNING)) {
                    editor(variation, flags)
                    session.runOnReady {
                        for (c in "\\zztest") check(processKey(c.code))
                        check(getCandidates(0, 12).isEmpty())
                        clearComposition()
                    }
                }
                editor(0)
                out.putString("step", "swipe N for backslash")
                input.backslash()
                withTimeout(2500) {
                    while (session.runOnReady { getRawInput() } != "\\") delay(15)
                }
                shown("\\")
                val all = session.runOnReady { getCandidates(0, 17) }
                val phrases = listOf("合成示例") + (1..12).map { "示例$it" }
                val punct = if (session.runOnReady { getRuntimeOption("full_shape") }) listOf("、", "＼")
                    else listOf("、", "\\", "＼")
                check(all.map { it.text } == phrases + punct && all.all { it.comment.isEmpty() })
                type("h")
                shown("\\h")
                draft("\\h", "合成示例")
                check(session.runOnReady { getCandidates(0, 2).size == 1 })
                commitWith(' ', "合成示例")
                input.backslash()
                shown("\\")
                type("zztest")
                shown("\\zztest")
                commitWith(' ', "示例1")
                out.putString("shortcuts", "N up: 13 synthetic rows + native punctuation, no labels; prefix, exact, protected editors: OK")
            }
            for (word in listOf("hello", "a", "wx", "nihc")) {
                type(word)
                commitWith('\n', word)
            }
            type("nihc")
            commitWith(' ', "你好")
            out.putString("english", "KeyView Enter -> hello, a, wx, nihc; Space -> 你好; exact editor output: OK")
            for ((base, code, expected) in listOf(
                Triple("tayzqrli", "be", "她有权力"), Triple("lili", "sl", "力力"),
            )) {
                type("$base/$code")
                if (checkToolbar) shown(base.chunked(2).joinToString("'") + "/$code")
                out.putString("step", "next repair $base")
                input.press('/')
                withTimeout(2500) {
                    while (session.runOnReady { getRawInput() } != "$base/") delay(15)
                }
                type("sl")
                draft("$base/sl", expected)
                commitWith(' ', expected)
            }
            out.putString("slash", "KeyView tayzqrli/be/sl and lili/sl/sl -> Space only -> 她有权力 and 力力: OK")
            type("tayzqrli/be")
            tapFirst("tayzqrli", "她有权利")
            type("/sl")
            commitWith(' ', "她有权力")
            type("tayzqrli/be")
            tapFirst("tayzqrli", "她有权利")
            type("/sl")
            tapFirst("tayzqrli", "她有权力")
            commitWith(' ', "她有权力")
            out.putString("frontend", "original KeyView + compact bar: tap -> /sl -> space; two taps -> space; exact editor output: OK")
            if (checkToolbar) {
                type("lili/sl")
                val choices = session.runOnReady { getCandidates(0, 12).map { it.text } }
                check(choices.size == 2 && choices.toSet() == setOf("力莉", "莉力"))
                out.putString("step", "swipe W")
                input.swipeDigit(2)
                draft("lili", choices[1])
                type("/sl")
                out.putString("step", "swipe Q")
                input.swipeDigit(1)
                draft("lili", "力力")
                commitWith(' ', "力力")
                out.putString("digits", "万象虎 W up (2), Q up (1): repeated li + /sl twice -> 力力 -> space: OK")
            }
        } finally {
            input.handleMessages = false
            events.cancel()
            worker.cancel()
            service.lifecycle.currentState = Lifecycle.State.DESTROYED
        }
    }

    override fun onStart() {
        val out = Bundle()
        try {
            waitForIdleSync()
            check(targetContext.packageName == "com.osfans.trime.bibi.nativeecho.debug")
            check(DataManager.userDataDir.canonicalFile == targetContext.filesDir.resolve("echo-rime").canonicalFile)
            runBlocking {
                withTimeout(47000) {
                    val session = RimeDaemon.createSession("native-echo-check")
                    Rime.setEchoEditorAllowed(false)
                    try {
                        session.runOnReady {
                            out.putString("step", "deploy")
                            while (selectedSchemaId().let { it.isBlank() || it == ".default" }) delay(150)
                            val schemas = selectedSchemata().map { it.id }
                            out.putString("schemas", schemas.joinToString())
                            check("echo_flypy" in schemas && "luna_pinyin" in schemas)
                            clearComposition()
                            selectSchema("luna_pinyin")
                            setRuntimeOption("ascii_mode", false)
                            simulateKeySequence("nihao")
                            check(getCandidates(0, 5).any { it.text == "你好" })
                            clearComposition()
                            check(selectSchema("echo_flypy"))
                            setRuntimeOption("ascii_mode", false)
                            setRuntimeOption("paging_mode", false)
                            out.putString("step", "native candidates")
                            for (c in "gsmbdeqrli") check(processKey(c.code))
                            val rows = getCandidates(0, 12)
                            check(rows.size == 12 && rows.first().text == "公民的权利") { "Echo did not deliver 12 candidates with expected first" }
                            for (c in "/sl,") check(processKey(c.code))
                            check(getRawInput() == "gsmbdeqrli/sl")
                            val repair = getCandidates(0, 12)
                            check(repair.first().text == "公民的权力" && repair.all { it.comment.isEmpty() })
                            out.putString("repair", "all /sl comments empty: OK")
                            check(processKey('/'.code))
                            check(getRawInput() == "gsmbdeqrli/")
                            check(processKey(0xff1b))  // cancel only the new, empty repair
                            check(getCandidates(0, 1).first().text == "公民的权力")
                            check(processKey(0xff08))  // undo the slash lock
                            check(getCandidates(0, 1).first().text == "公民的权利")
                            check(processKey(0xff08))
                            check(getCandidates(0, 1).first().text == "公民的权利")  // gsmbdeqrl
                            check(!commitComposition() && getRawInput().isEmpty())
                            for (c in "gsmbdeqrli/sl") check(processKey(c.code))
                            check(!commitComposition() && getRawInput().isEmpty())
                            clearComposition()
                            out.putString("backend", "luna -> echo, 12 choices, /sl, guard, cancel, backspace, direct commit guard: OK")
                            out.putString("step", "local locks")
                            for (c in "tayzqrli/be1/sl1") check(processKey(c.code))
                            check(getRawInput() == "tayzqrli")
                            check(getCandidates(0, 1).first().text == "她有权力")
                            for (c in "de") check(processKey(c.code))
                            val extended = getCandidates(0, 12)
                            check(extended.isNotEmpty() && extended.all { it.text[0] == '她' && it.text[3] == '力' })
                            repeat(2) { check(processKey(0xff08)) }
                            for (expected in listOf("她有权力", "她有权利", "他有权利")) {
                                check(getCandidates(0, 1).first().text == expected)
                                check(processKey(0xff08))
                            }
                            check(getRawInput() == "tayzqrl")
                            clearComposition()
                            out.putString("locks", "two digits, continuation, backspace deletes suffix then undoes both edits: OK")
                            // Time each half through the Rime API (not display).
                            out.putString("step", "hot pairs")
                            val initials = mutableListOf<Long>()
                            val elapsed = mutableListOf<Long>()
                            repeat(10) {
                                for ((i, c) in "gsmbdeqrli".withIndex()) {
                                    val t = SystemClock.elapsedRealtimeNanos()
                                    check(processKey(c.code))
                                    check(getCandidates(0, 1).isNotEmpty())
                                    val samples = if (i % 2 == 1) elapsed else initials
                                    samples.add((SystemClock.elapsedRealtimeNanos() - t) / 1000)
                                }
                                clearComposition()
                            }
                            initials.sort()
                            out.putString("initial_us", "50 initials (1..5), median=${initials[24]}, p95=${initials[47]}")
                            elapsed.sort()
                            out.putString("warm_us", "50 pairs (1..5), median=${elapsed[24]}, p95=${elapsed[47]}")
                            ThemeManager.init(targetContext.resources.configuration)
                        }
                        if (checkDeploy) exerciseDeploy(session, out)
                        withContext(Dispatchers.Main) { exercise(session, out) }
                        session.runOnReady {
                            out.putString("step", "switch back")
                            check(selectSchema("luna_pinyin"))
                            setRuntimeOption("ascii_mode", false)
                            simulateKeySequence("nihao")
                            check(getCandidates(0, 5).any { it.text == "你好" })
                            clearComposition()
                            check(selectSchema("echo_flypy"))
                            setRuntimeOption("ascii_mode", false)
                            for (c in "nihc") check(processKey(c.code))
                            check(getCandidates(0, 1).first().text == "你好")
                            clearComposition()
                            out.putString("return", "echo -> luna -> echo: OK")
                        }
                        if (checkLearning) withContext(Dispatchers.Main) { exerciseLearning(session, out) }
                    } finally {
                        Rime.setEchoEditorAllowed(false)
                        RimeDaemon.destroySession("native-echo-check")
                    }
                }
            }
            out.putString("status", "PASS")
            finish(Activity.RESULT_OK, out)
        } catch (failure: Throwable) {
            out.putString("failure", android.util.Log.getStackTraceString(failure).take(2400))
            finish(Activity.RESULT_CANCELED, out)
        }
    }
}
