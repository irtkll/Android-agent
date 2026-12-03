package dev.androidagent;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.RadialGradient;
import android.graphics.Shader;
import android.util.AttributeSet;
import android.view.View;

/**
 * 品牌球：青玉渐变圆 + 深色四角星。头部、助手头像和空状态共用，
 * 让「Agent」这个身份在界面里始终是同一枚符号。
 */
public final class BrandOrb extends View {
    private final Paint 球体 = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint 描边 = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint 星形 = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Path 路径 = new Path();
    private float 密度 = 1f;

    public BrandOrb(Context context) {
        this(context, null);
    }

    public BrandOrb(Context context, AttributeSet attrs) {
        super(context, attrs);
        密度 = getResources().getDisplayMetrics().density;
        球体.setStyle(Paint.Style.FILL);
        描边.setStyle(Paint.Style.STROKE);
        描边.setStrokeWidth(1f * 密度);
        描边.setColor(0x33FFFFFF);
        星形.setStyle(Paint.Style.FILL);
        星形.setColor(0xFF04231B);
    }

    @Override
    protected void onMeasure(int widthMeasureSpec, int heightMeasureSpec) {
        int 默认 = (int) (32 * 密度);
        setMeasuredDimension(resolveSize(默认, widthMeasureSpec),
                resolveSize(默认, heightMeasureSpec));
    }

    @Override
    protected void onDraw(Canvas canvas) {
        super.onDraw(canvas);
        float 宽 = getWidth();
        float 高 = getHeight();
        float 半径 = Math.min(宽, 高) * 0.5f - 密度;
        float 圆心X = 宽 * 0.5f;
        float 圆心Y = 高 * 0.5f;
        球体.setShader(new RadialGradient(
                圆心X - 半径 * 0.38f, 圆心Y - 半径 * 0.45f, 半径 * 1.55f,
                new int[]{0xFFB8F8E2, 0xFF5FE0BA, 0xFF1E9277},
                new float[]{0f, 0.52f, 1f},
                Shader.TileMode.CLAMP));
        canvas.drawCircle(圆心X, 圆心Y, 半径, 球体);
        canvas.drawCircle(圆心X, 圆心Y, 半径 - 0.5f * 密度, 描边);

        float 尖 = 半径 * 0.52f;
        float 腰 = 半径 * 0.14f;
        路径.reset();
        路径.moveTo(圆心X, 圆心Y - 尖);
        路径.quadTo(圆心X + 腰, 圆心Y - 腰, 圆心X + 尖, 圆心Y);
        路径.quadTo(圆心X + 腰, 圆心Y + 腰, 圆心X, 圆心Y + 尖);
        路径.quadTo(圆心X - 腰, 圆心Y + 腰, 圆心X - 尖, 圆心Y);
        路径.quadTo(圆心X - 腰, 圆心Y - 腰, 圆心X, 圆心Y - 尖);
        路径.close();
        canvas.drawPath(路径, 星形);

        星形.setColor(0x66FFFFFF);
        canvas.drawCircle(圆心X - 半径 * 0.34f, 圆心Y - 半径 * 0.38f,
                半径 * 0.09f, 星形);
        星形.setColor(0xFF04231B);
    }
}
