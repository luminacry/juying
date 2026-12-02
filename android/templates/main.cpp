#define AINO_IMPLEMENTATION
#include "aino.hpp"

static int run_app(aino::WindowConfig config) {
    aino::Window window(config);
    if (!window.ok()) return 1;

    bool dark = false;
    int clicks = 0;
    std::string text;

    window.run([&](aino::Ui& ui) {
        const auto& theme = ui.theme();
        ui.clear(theme.is_dark() ? theme.window_bg : aino::Color::hex(0xF5F5F7));
        const float width = std::min(680.0f, std::max(1.0f, ui.width() - 56.0f));
        const float x = (ui.width() - width) * 0.5f;

        ui.heading("我的应用", {x, 28, width, 40}, aino::Style().font(26));
        const std::string description = "编辑 main.cpp，开始创建你的应用。";
        const auto description_style = aino::Style().font(13).wrap_text();
        const float description_height = ui.text_height(description, width, description_style);
        ui.muted_text(description, {x, 76, width, description_height}, description_style);

        const float top = 76 + description_height + 24;
        const aino::Rect viewport(x, top, width, std::max(1.0f, ui.height() - top - 28));
        auto scroll = ui.scroll(viewport, 308);
        const float y = viewport.y - scroll.offset;
        const auto group_style = aino::Style().font(13).semi_bold().color(theme.label2);
        const auto card_style = aino::Style()
            .background(theme.is_dark() ? theme.card_bg : theme.control_bg)
            .corner(12);

        ui.label("偏好设置", {x, y, width, 24}, group_style);
        ui.panel({x, y + 36, width, 64}, card_style);
        ui.label("深色外观", {x + 16, y + 36, std::max(1.0f, width - 100), 64});
        if (ui.toggle(&dark, {x + width - 68, y + 54, 52, 28})) {
            window.set_theme(dark ? aino::Theme::dark() : aino::Theme::light());
        }

        ui.label("试试交互", {x, y + 124, width, 24}, group_style);
        ui.panel({x, y + 160, width, 148}, card_style);
        ui.label("输入内容", {x + 16, y + 176, width - 32, 20});
        ui.input(&text, {x + 16, y + 204, width - 32, 36}, aino::Style().hint("你好，aino"));
        if (ui.button("点击次数：" + std::to_string(clicks), {x + 16, y + 256, width - 32, 36})) {
            ++clicks;
        }
    });
    return 0;
}

#ifdef AINO_PLATFORM_ANDROID
static void android_app(aino::detail::AndroidApp* app) {
    aino::WindowConfig config;
    config.native_surface = app->window;
    config.ime_java_class = "dev.aino.bridge.AinoImeView";
    run_app(config);
}
AINO_ANDROID_MAIN(android_app)
#else
int main() {
    aino::WindowConfig config;
    config.title = "aino Starter";
    config.width = 390;
    config.height = 720;
    config.min_width = 320;
    config.min_height = 480;
    return run_app(config);
}
#endif
