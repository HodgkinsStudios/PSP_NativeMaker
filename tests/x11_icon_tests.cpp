#include "../tools/x11_window_icon.hpp"
#include <iostream>
int main() {
    Display* d = XOpenDisplay(nullptr);
    if (!d) return 1;
    auto w = XCreateSimpleWindow(d, DefaultRootWindow(d), 0, 0, 64, 64, 0, 0, 0);
    nm_host_tools::set_window_icon(d, w);
    Atom type{}; int format{}; unsigned long count{}, remaining{}; unsigned char* bytes{};
    const auto status = XGetWindowProperty(d, w, XInternAtom(d, "_NET_WM_ICON", False),
        0, 4098, False, XA_CARDINAL, &type, &format, &count, &remaining, &bytes);
    bool ok = status == Success && type == XA_CARDINAL && format == 32 && count == 4098 && remaining == 0 && bytes;
    if (ok) {
        const auto* actual = reinterpret_cast<const unsigned long*>(bytes);
        for (unsigned i = 0; i < count; ++i)
            if ((actual[i] & 0xffffffffUL) != nm_host_tools::window_icon[i]) ok = false;
    }
    if (bytes) XFree(bytes);
    XDestroyWindow(d, w); XCloseDisplay(d);
    std::cout << (ok ? "X11 project icon verified (64x64, all pixels)" : "X11 icon property mismatch") << '\n';
    return ok ? 0 : 1;
}
