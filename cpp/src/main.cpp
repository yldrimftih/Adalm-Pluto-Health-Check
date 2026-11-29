// ADALM-Pluto Health Check - C++ / Dear ImGui front end.
//   pluto_health_gui [--sim] [--root DIR] [--demo DIR]
#include <GLFW/glfw3.h>
#include <imgui.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_opengl3.h>
#include <implot.h>

#include <cstdio>
#include <cstring>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#include "app.hpp"
#include "config.hpp"

#ifdef _WIN32
#include <windows.h>
#endif

static void save_bmp(const std::string& path, int w, int h) {
    std::vector<unsigned char> px(size_t(w) * h * 4);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
    std::ofstream f(path, std::ios::binary);
    uint32_t data = uint32_t(w * h * 4), size = 54 + data;
    unsigned char hdr[54] = {'B', 'M'};
    std::memcpy(hdr + 2, &size, 4);
    uint32_t off = 54, dib = 40;
    std::memcpy(hdr + 10, &off, 4);
    std::memcpy(hdr + 14, &dib, 4);
    int32_t ww = w, hh = h;   // positive height = bottom-up, matches glReadPixels
    std::memcpy(hdr + 18, &ww, 4);
    std::memcpy(hdr + 22, &hh, 4);
    uint16_t planes = 1, bpp = 32;
    std::memcpy(hdr + 26, &planes, 2);
    std::memcpy(hdr + 28, &bpp, 2);
    std::memcpy(hdr + 34, &data, 4);
    f.write(reinterpret_cast<char*>(hdr), 54);
    for (size_t i = 0; i < px.size(); i += 4) std::swap(px[i], px[i + 2]);   // RGBA -> BGRA
    f.write(reinterpret_cast<char*>(px.data()), std::streamsize(px.size()));
}

int main(int argc, char** argv) {
    bool sim = false;
    std::string demo;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--sim") sim = true;
        else if (a == "--root" && i + 1 < argc) cfg::set_repo_root(argv[++i]);
        else if (a == "--demo" && i + 1 < argc) {
            demo = argv[++i];
            sim = true;
        }
    }
    if (!cfg::locate_root_from(cfg::fs::current_path())) cfg::locate_root_from(cfg::fs::path(argv[0]).parent_path());

    if (!glfwInit()) return 1;
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 0);
    std::string title = std::string("ADALM-Pluto Health Check ") + cfg::TOOL_VERSION + " (C++)" + (sim ? " [SIMULATOR]" : "");
    GLFWwindow* win = glfwCreateWindow(1600, 980, title.c_str(), nullptr, nullptr);
    if (!win) return 1;
    glfwMakeContextCurrent(win);
    glfwSwapInterval(1);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImPlot::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    float xs = 1, ys = 1;
    glfwGetWindowContentScale(win, &xs, &ys);
    float scale = xs > 0 ? xs : 1.0f;
    const char* fonts[] = {"C:\\Windows\\Fonts\\segoeui.ttf", "C:\\Windows\\Fonts\\arial.ttf",
                           "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf"};
    bool font = false;
    for (auto* f : fonts) {
        if (std::ifstream(f).good()) {
            io.Fonts->AddFontFromFileTTF(f, 16.0f * scale);
            font = true;
            break;
        }
    }
    if (!font) io.Fonts->AddFontDefault();
    ImGui::StyleColorsDark();
    ImGui::GetStyle().ScaleAllSizes(scale);
    ImGui::GetStyle().FrameRounding = 3;
    ImGui_ImplGlfw_InitForOpenGL(win, true);
    ImGui_ImplOpenGL3_Init("#version 130");

    {
        auto app = std::make_unique<App>(sim, demo);
        while (!glfwWindowShouldClose(win) && !app->want_quit()) {
            glfwPollEvents();
            ImGui_ImplOpenGL3_NewFrame();
            ImGui_ImplGlfw_NewFrame();
            ImGui::NewFrame();
            app->draw();
            ImGui::Render();
            int w, h;
            glfwGetFramebufferSize(win, &w, &h);
            glViewport(0, 0, w, h);
            glClearColor(0.08f, 0.08f, 0.10f, 1);
            glClear(GL_COLOR_BUFFER_BIT);
            ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
            std::string shot;
            if (app->want_screenshot(shot)) save_bmp(shot, w, h);
            glfwSwapBuffers(win);
        }
    }   // App (threads, devices, GL texture) goes away while the GL context is alive

    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImPlot::DestroyContext();
    ImGui::DestroyContext();
    glfwDestroyWindow(win);
    glfwTerminate();
    return 0;
}

#ifdef _WIN32
// GUI subsystem entry point (no console window) when linked with -mwindows
int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int) { return main(__argc, __argv); }
#endif
