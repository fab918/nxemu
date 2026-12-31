package org.nxemu.ui.emulation

import android.app.Activity
import android.app.Presentation
import android.hardware.display.DisplayManager
import android.os.Bundle
import android.util.DisplayMetrics
import android.util.Log
import android.view.Choreographer
import android.view.Display
import android.view.MotionEvent
import android.view.SurfaceHolder
import android.view.SurfaceView
import org.nxemu.NativeLibrary
import kotlin.math.hypot

/** companion_jni.cpp */
object CompanionNative {
    const val RUNNING = 1 // CompanionState::Running

    @JvmStatic external fun state(): Int
    @JvmStatic external fun setSurface(surface: android.view.Surface?)
    @JvmStatic external fun draw(): Boolean
    @JvmStatic external fun touch(finger: Int, x: Float, y: Float, down: Boolean)
    @JvmStatic external fun setPanel(width: Int, height: Int)
    @JvmStatic external fun setShown(shown: Boolean)
}

/**
 * The game's companion package (the Eden Duo / Peanuts Native format) on the device's own second screen, such as
 * the AYN Thor's bottom screen. "Automatic" in the settings uses it when there is one; a TV or a monitor is not one.
 */
class CompanionScreen(private val activity: Activity) : DisplayManager.DisplayListener, Choreographer.FrameCallback {
    private val displays = activity.getSystemService(DisplayManager::class.java)
    private var page: Page? = null
    private var attached = false
    private var screen: Display? = null // the second screen while there is one: the page is looked for each frame

    /** Before the game starts: the setting "Automatic" starts a companion only with a second screen */
    fun attach() {
        attached = true
        displays.registerDisplayListener(this, null)
        refresh()
    }

    fun detach() {
        attached = false
        displays.unregisterDisplayListener(this)
        refresh()
    }

    /** Whether there is a second screen, for the setting, and the frame loop that runs only while there is one */
    private fun refresh() {
        val found = if (attached) deviceScreen() else null
        if (attached) NativeLibrary.setSettingBool(AVAILABLE, found != null)
        if (found?.displayId == screen?.displayId) return
        close()
        if (screen == null) Choreographer.getInstance().postFrameCallback(this)
        if (found == null) Choreographer.getInstance().removeFrameCallback(this)
        screen = found
        if (found != null) Log.i(TAG, "second screen: display ${found.displayId} \"${found.name}\"")
    }

    override fun doFrame(frameTimeNanos: Long) {
        val display = screen ?: return
        val running = CompanionNative.state() == CompanionNative.RUNNING
        if (running && page == null) {
            if (!open(display)) return
        } else if (!running && page != null) {
            close()
        }
        if (page?.ready == true) CompanionNative.draw()
        Choreographer.getInstance().postFrameCallback(this)
    }

    override fun onDisplayAdded(displayId: Int) = refresh()

    override fun onDisplayRemoved(displayId: Int) = refresh()

    override fun onDisplayChanged(displayId: Int) {}

    /** False when the screen takes no page: the frame loop stops until the displays change */
    private fun open(display: Display): Boolean = try {
        page = Page(display).also { it.show() }
        CompanionNative.setShown(true)
        true
    } catch (e: RuntimeException) {
        Log.w(TAG, "no page on display ${display.displayId}", e)
        page = null
        screen = null
        false
    }

    private fun close() {
        val shown = page ?: return
        page = null
        CompanionNative.setShown(false)
        shown.dismiss()
    }

    /** The page, drawn by companion_jni.cpp into a surface filling the second screen */
    private inner class Page(display: Display) : Presentation(activity, display), SurfaceHolder.Callback {
        var ready = false

        override fun onCreate(savedInstanceState: Bundle?) {
            super.onCreate(savedInstanceState)
            val view = SurfaceView(context)
            view.holder.addCallback(this)
            view.setOnTouchListener { v, event -> touch(event, v.width, v.height); true }
            setContentView(view)
        }

        override fun surfaceCreated(holder: SurfaceHolder) {}

        override fun surfaceChanged(holder: SurfaceHolder, format: Int, width: Int, height: Int) {
            CompanionNative.setSurface(holder.surface)
            CompanionNative.setPanel(width, height)
            ready = true
        }

        override fun surfaceDestroyed(holder: SurfaceHolder) {
            ready = false
            CompanionNative.setSurface(null)
        }

        private fun touch(event: MotionEvent, width: Int, height: Int) {
            if (width <= 0 || height <= 0) return
            val lifted = when (event.actionMasked) {
                MotionEvent.ACTION_UP, MotionEvent.ACTION_POINTER_UP -> event.actionIndex
                MotionEvent.ACTION_CANCEL -> -2
                else -> -1
            }
            for (i in 0 until event.pointerCount) {
                val down = lifted != -2 && lifted != i
                CompanionNative.touch(event.getPointerId(i), event.getX(i) / width, event.getY(i) / height, down)
            }
        }
    }

    /** The device's own second screen, by Peanuts Native's rules (ScreenRole.java): built in, or a clip-on screen */
    private fun deviceScreen(): Display? {
        val all = LinkedHashMap<Int, Display>()
        displays.getDisplays(DisplayManager.DISPLAY_CATEGORY_PRESENTATION).forEach { all[it.displayId] = it }
        displays.displays.forEach { all[it.displayId] = it }
        return all.values.firstOrNull { isDeviceScreen(it) }
    }

    private fun isDeviceScreen(d: Display): Boolean {
        if (d.displayId == Display.DEFAULT_DISPLAY || !d.isValid || d.flags and Display.FLAG_PRIVATE != 0) return false
        val type = type(d)
        if (copyOfDefault(d, type)) return false
        return when (type) {
            TYPE_INTERNAL -> true
            TYPE_EXTERNAL -> clipOn(d)
            TYPE_UNKNOWN -> productInfo(d) && clipOn(d)
            else -> false // Wi-Fi, overlay or virtual: a TV or another app's display
        }
    }

    private fun clipOn(d: Display): Boolean = inches(d).let { it > 0 && it <= CLIP_ON_MAX_INCHES }

    @Suppress("DEPRECATION")
    private fun inches(d: Display): Double {
        val m = DisplayMetrics().also { d.getRealMetrics(it) }
        if (m.widthPixels <= 0 || m.heightPixels <= 0 || m.xdpi < 20 || m.ydpi < 20) return 0.0
        return hypot(m.widthPixels / m.xdpi.toDouble(), m.heightPixels / m.ydpi.toDouble())
    }

    /** A mirror of the main screen, which some devices list as a display of its own */
    @Suppress("DEPRECATION")
    private fun copyOfDefault(d: Display, type: Int): Boolean {
        val main = displays.getDisplay(Display.DEFAULT_DISPLAY) ?: return false
        if (type != TYPE_INTERNAL && type != TYPE_UNKNOWN || d.name != main.name) return false
        val m = DisplayMetrics().also { d.getRealMetrics(it) }
        val mm = DisplayMetrics().also { main.getRealMetrics(it) }
        return m.widthPixels == mm.widthPixels && m.heightPixels == mm.heightPixels ||
            m.widthPixels == mm.heightPixels && m.heightPixels == mm.widthPixels
    }

    private fun productInfo(d: Display): Boolean =
        android.os.Build.VERSION.SDK_INT >= 31 && runCatching { d.deviceProductInfo != null }.getOrDefault(false)

    private fun type(d: Display): Int = runCatching {
        (Display::class.java.getMethod("getType").invoke(d) as Int).takeIf { it in TYPE_INTERNAL..TYPE_VIRTUAL }
    }.getOrNull() ?: TYPE_UNKNOWN

    private companion object {
        const val TAG = "NXEmu-Companion"
        const val AVAILABLE = "nxos:CompanionScreenAvailable"
        const val CLIP_ON_MAX_INCHES = 9.0
        // Display.getType (hidden)
        const val TYPE_UNKNOWN = 0
        const val TYPE_INTERNAL = 1
        const val TYPE_EXTERNAL = 2
        const val TYPE_VIRTUAL = 5
    }
}
