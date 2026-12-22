package io.github.udaykiriti.offbeat.remote.player

import android.app.PendingIntent
import android.appwidget.AppWidgetManager
import android.appwidget.AppWidgetProvider
import android.content.ComponentName
import android.content.Context
import android.content.Intent
import android.graphics.Bitmap
import android.graphics.BitmapShader
import android.graphics.Canvas
import android.graphics.Paint
import android.graphics.RectF
import android.graphics.Shader
import android.widget.RemoteViews
import io.github.udaykiriti.offbeat.remote.MainActivity
import io.github.udaykiriti.offbeat.remote.R

/**
 * The home-screen widget: the phone player's cover, title and artist, previous, play or pause and next; a tap
 * elsewhere opens the app. PlayerService draws it when one of those changes; its buttons go to the service's
 * actions, as the notification's do, so Play with nothing loaded resumes the saved queue.
 */
class PlayerWidget : AppWidgetProvider() {
    override fun onUpdate(ctx: Context, mgr: AppWidgetManager, ids: IntArray) {
        PlayerService.instance?.refreshWidget() ?: update(ctx, null, false, null)
    }

    companion object {
        fun update(ctx: Context, s: Song?, playing: Boolean, art: Bitmap?) {
            val mgr = AppWidgetManager.getInstance(ctx) ?: return
            val ids = mgr.getAppWidgetIds(ComponentName(ctx, PlayerWidget::class.java))
            if (ids.isEmpty()) return
            val v = RemoteViews(ctx.packageName, R.layout.widget_player)
            v.setTextViewText(R.id.widget_title, s?.title ?: ctx.getString(R.string.app_name))
            v.setTextViewText(R.id.widget_artist, s?.artist ?: "")
            v.setViewVisibility(R.id.widget_artist, if (s?.artist.isNullOrEmpty()) android.view.View.GONE else android.view.View.VISIBLE)  // the title alone sits centred
            if (art != null) v.setImageViewBitmap(R.id.widget_cover, rounded(art)) else v.setImageViewResource(R.id.widget_cover, R.drawable.widget_cover)
            v.setImageViewResource(R.id.widget_toggle, if (playing) R.drawable.widget_pause else R.drawable.widget_play)
            v.setContentDescription(R.id.widget_toggle, ctx.getString(if (playing) R.string.pause else R.string.play))
            v.setOnClickPendingIntent(R.id.widget_prev, action(ctx, "prev"))
            v.setOnClickPendingIntent(R.id.widget_toggle, action(ctx, "toggle"))
            v.setOnClickPendingIntent(R.id.widget_next, action(ctx, "next"))
            v.setOnClickPendingIntent(android.R.id.background, PendingIntent.getActivity(ctx, 0,
                Intent(ctx, MainActivity::class.java), PendingIntent.FLAG_IMMUTABLE))
            mgr.updateAppWidget(ids, v)
        }

        // Started in the foreground as the notification's buttons are; a widget tap allows that on Android 12 and up.
        private fun action(ctx: Context, act: String) = PendingIntent.getForegroundService(ctx, act.hashCode(),
            Intent(ctx, PlayerService::class.java).setAction(act), PendingIntent.FLAG_IMMUTABLE)

        // 160 px with the corners of the layout's cover: the 512 px lock-screen one is too big to send to the launcher.
        private fun rounded(b: Bitmap): Bitmap {
            val px = 160
            val small = Bitmap.createScaledBitmap(if (b.config == Bitmap.Config.HARDWARE) b.copy(Bitmap.Config.ARGB_8888, false) else b, px, px, true)
            val out = Bitmap.createBitmap(px, px, Bitmap.Config.ARGB_8888)
            val paint = Paint(Paint.ANTI_ALIAS_FLAG).apply { shader = BitmapShader(small, Shader.TileMode.CLAMP, Shader.TileMode.CLAMP) }
            Canvas(out).drawRoundRect(RectF(0f, 0f, px.toFloat(), px.toFloat()), px * 0.25f, px * 0.25f, paint)
            return out
        }
    }
}
