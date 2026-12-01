package dev.androidagent;

import android.animation.ValueAnimator;
import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.RectF;
import android.util.AttributeSet;
import android.view.View;
import android.view.animation.DecelerateInterpolator;

import com.google.android.material.color.MaterialColors;

import java.util.Locale;

public final class UsageRingView extends View {
    private final Paint trackPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint progressPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint textPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final RectF arc = new RectF();
    private float trackColor;
    private float primaryColor;
    private float textColor;
    private float displayedFraction;
    private float targetFraction;
    private long tokens;
    private long window;
    private double cacheRate;
    private ValueAnimator animator;

    public UsageRingView(Context context) {
        this(context, null);
    }

    public UsageRingView(Context context, AttributeSet attrs) {
        super(context, attrs);
        trackColor = MaterialColors.getColor(this,
                com.google.android.material.R.attr.colorSurfaceContainerHigh);
        primaryColor = MaterialColors.getColor(this,
                com.google.android.material.R.attr.colorPrimary);
        textColor = MaterialColors.getColor(this,
                com.google.android.material.R.attr.colorOnSurfaceVariant);
        float density = getResources().getDisplayMetrics().density;
        trackPaint.setStyle(Paint.Style.STROKE);
        trackPaint.setStrokeWidth(2.8f * density);
        trackPaint.setColor((int) trackColor);
        progressPaint.setStyle(Paint.Style.STROKE);
        progressPaint.setStrokeWidth(2.8f * density);
        progressPaint.setStrokeCap(Paint.Cap.ROUND);
        progressPaint.setColor((int) primaryColor);
        textPaint.setTextSize(10.5f * getResources().getDisplayMetrics().scaledDensity);
        textPaint.setColor((int) textColor);
        setClickable(true);
        setFocusable(true);
        setContentDescription("上下文用量");
    }

    public void setCompact(boolean compact) {
        textPaint.setTextSize((compact ? 9f : 10.5f) *
                getResources().getDisplayMetrics().scaledDensity);
        invalidate();
    }

    public void setUsage(long tokens, long window, double cacheRate) {
        this.tokens = Math.max(0, tokens);
        this.window = Math.max(0, window);
        this.cacheRate = cacheRate;
        float newTarget = window > 0 ? (float) tokens / (float) window : 0f;
        if (newTarget > 1f) newTarget = 1f;
        targetFraction = newTarget;
        if (animator != null) {
            animator.cancel();
        }
        animator = ValueAnimator.ofFloat(displayedFraction, targetFraction)
                .setDuration(360);
        animator.setInterpolator(new DecelerateInterpolator(1.6f));
        animator.addUpdateListener(a -> {
            displayedFraction = (float) a.getAnimatedValue();
            invalidate();
        });
        animator.start();
    }

    public String percentText() {
        if (window <= 0) {
            return "?";
        }
        double percent = targetFraction * 100.0;
        if (percent > 0.0 && percent < 0.1) {
            return "<0.1%";
        }
        return String.format(Locale.US, "%.1f%%", percent);
    }

    public long tokens() {
        return tokens;
    }

    public long window() {
        return window;
    }

    public double cacheRate() {
        return cacheRate;
    }

    @Override
    protected void onMeasure(int widthMeasureSpec, int heightMeasureSpec) {
        float density = getResources().getDisplayMetrics().density;
        int size = (int) (48 * density);
        setMeasuredDimension(resolveSize(size, widthMeasureSpec),
                resolveSize(size, heightMeasureSpec));
    }

    @Override
    protected void onDraw(Canvas canvas) {
        super.onDraw(canvas);
        float density = getResources().getDisplayMetrics().density;
        float radius = Math.min(getWidth(), getHeight()) * 0.5f - 4 * density;
        float cx = getWidth() * 0.5f;
        float cy = getHeight() * 0.5f;
        arc.set(cx - radius, cy - radius, cx + radius, cy + radius);
        canvas.drawArc(arc, 0, 360, false, trackPaint);
        if (displayedFraction > 0.0005f) {
            canvas.drawArc(arc, -90, 360 * displayedFraction, false,
                    progressPaint);
        }
        String label = percentText();
        float textWidth = textPaint.measureText(label);
        canvas.drawText(label, cx - textWidth * 0.5f,
                cy + textPaint.getTextSize() * 0.36f, textPaint);
    }

    @Override
    protected void onDetachedFromWindow() {
        if (animator != null) {
            animator.cancel();
            animator = null;
        }
        super.onDetachedFromWindow();
    }
}
