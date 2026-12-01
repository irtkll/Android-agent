package dev.androidagent;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.RectF;
import android.view.View;

import com.google.android.material.color.MaterialColors;

import java.util.Locale;

public final class UsageChartView extends View {
    private final long[] 数值;
    private final String[] 名称;
    private final int[] 颜色;
    private final Paint 画笔 = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint 文字画笔 = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final RectF 矩形 = new RectF();
    private final int 文字色;
    private final int 次要文字色;

    public UsageChartView(Context 上下文, long[] 数值, String[] 名称,
                          int[] 颜色) {
        super(上下文);
        this.数值 = 数值.clone();
        this.名称 = 名称;
        this.颜色 = 颜色;
        文字色 = MaterialColors.getColor(this,
                com.google.android.material.R.attr.colorOnSurface, Color.WHITE);
        次要文字色 = MaterialColors.getColor(this,
                com.google.android.material.R.attr.colorOnSurfaceVariant,
                Color.LTGRAY);
        文字画笔.setTextSize(12 * getResources().getDisplayMetrics().scaledDensity);
        文字画笔.setColor(次要文字色);
    }

    public void setData(long[] 新数值) {
        if (新数值 == null) {
            return;
        }
        int 数量 = Math.min(新数值.length, 数值.length);
        for (int 索引 = 0; 索引 < 数量; 索引++) {
            数值[索引] = Math.max(0, 新数值[索引]);
        }
        invalidate();
    }

    private int dp(float 值) {
        return (int) (值 * getResources().getDisplayMetrics().density);
    }

    @Override
    protected void onMeasure(int 宽规格, int 高规格) {
        int 宽 = resolveSize(dp(280), 宽规格);
        setMeasuredDimension(宽, dp(18 + 12 + 名称.length * 24 + 6));
    }

    @Override
    protected void onDraw(Canvas 画布) {
        super.onDraw(画布);
        long 总数 = 0;
        for (long 值 : 数值) {
            总数 += Math.max(0, 值);
        }
        float 左 = dp(4);
        float 右 = getWidth() - dp(4);
        float 上 = dp(4);
        float 下 = 上 + dp(14);
        画笔.setStyle(Paint.Style.FILL);
        if (总数 <= 0) {
            画笔.setColor(0xFF3A3C3F);
            矩形.set(左, 上, 右, 下);
            画布.drawRoundRect(矩形, dp(7), dp(7), 画笔);
        } else {
            float 当前 = 左;
            for (int 索引 = 0; 索引 < 数值.length; 索引++) {
                long 值 = Math.max(0, 数值[索引]);
                if (值 == 0) continue;
                float 宽 = (右 - 左) * (float) 值 / (float) 总数;
                画笔.setColor(颜色[索引]);
                矩形.set(当前, 上, Math.min(右, 当前 + 宽), 下);
                画布.drawRect(矩形, 画笔);
                当前 += 宽;
            }
        }

        float 行高 = dp(24);
        float 基线 = 下 + dp(22);
        for (int 索引 = 0; 索引 < 名称.length; 索引++) {
            long 值 = Math.max(0, 数值[索引]);
            double 比例 = 总数 > 0 ? 值 * 100.0 / 总数 : 0;
            画笔.setColor(颜色[索引]);
            画布.drawCircle(左 + dp(5), 基线 - dp(4), dp(5), 画笔);
            文字画笔.setColor(文字色);
            文字画笔.setTextAlign(Paint.Align.LEFT);
            画布.drawText(名称[索引], 左 + dp(16), 基线, 文字画笔);
            文字画笔.setColor(次要文字色);
            文字画笔.setTextAlign(Paint.Align.RIGHT);
            画布.drawText(String.format(Locale.US, "%d  %.1f%%", 值, 比例),
                    右, 基线, 文字画笔);
            基线 += 行高;
        }
    }
}
