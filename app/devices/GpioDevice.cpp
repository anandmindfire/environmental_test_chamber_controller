#include "GpioDevice.h"

#ifdef HAVE_LIBGPIOD
#include <gpiod.h>
#endif

namespace {

// -----------------------------------------------------------------------------
// Fake backend: files shared with chamber-sim.
// -----------------------------------------------------------------------------
class FileGpioBackend : public IGpioBackend {
public:
    explicit FileGpioBackend(std::string base) : base_(std::move(base)) {}
    bool open(std::string* error) override {
        if (!gpio::readInputsFile(base_)) {
            if (error) *error = "GPIO fake file " + base_ + ".in not found (is chamber-sim running?)";
            return false;
        }
        return true;
    }
    void close() override {}
    std::optional<gpio::Inputs> readInputs() override { return gpio::readInputsFile(base_); }
    bool writeOutputs(const gpio::Outputs& out) override { return gpio::writeOutputsFile(base_, out); }

private:
    std::string base_;
};

#ifdef HAVE_LIBGPIOD
std::string chipPath(const std::string& spec) {
    return spec.rfind('/', 0) == 0 ? spec : "/dev/" + spec;   // "gpiochip1" -> "/dev/gpiochip1"
}

#if defined(GPIOD_V2)
// -----------------------------------------------------------------------------
// libgpiod v2 (Ubuntu 24.10+, Homebrew-free Linux distros with libgpiod 2.x).
// One "line request" owns all six lines.
// -----------------------------------------------------------------------------
class LibgpiodBackend : public IGpioBackend {
public:
    explicit LibgpiodBackend(std::string spec) : spec_(std::move(spec)) {}
    ~LibgpiodBackend() override { close(); }

    bool open(std::string* error) override {
        close();
        chip_ = gpiod_chip_open(chipPath(spec_).c_str());
        if (!chip_) return fail(error, "cannot open " + chipPath(spec_));

        gpiod_line_settings* in = gpiod_line_settings_new();
        gpiod_line_settings* out = gpiod_line_settings_new();
        gpiod_line_config* cfg = gpiod_line_config_new();
        gpiod_request_config* req = gpiod_request_config_new();
        bool ok = in && out && cfg && req;
        if (ok) {
            gpiod_line_settings_set_direction(in, GPIOD_LINE_DIRECTION_INPUT);
            gpiod_line_settings_set_direction(out, GPIOD_LINE_DIRECTION_OUTPUT);
            gpiod_line_settings_set_output_value(out, GPIOD_LINE_VALUE_INACTIVE);
            const unsigned inputs[] = {gpio::kLineDoor, gpio::kLineEstop};
            const unsigned outputs[] = {gpio::kLineLock, gpio::kLineGreen, gpio::kLineAmber, gpio::kLineRed};
            ok = gpiod_line_config_add_line_settings(cfg, inputs, 2, in) == 0 &&
                 gpiod_line_config_add_line_settings(cfg, outputs, 4, out) == 0;
            gpiod_request_config_set_consumer(req, "chamberctl");
            if (ok) request_ = gpiod_chip_request_lines(chip_, req, cfg);
            ok = ok && request_ != nullptr;
        }
        if (req) gpiod_request_config_free(req);
        if (cfg) gpiod_line_config_free(cfg);
        if (out) gpiod_line_settings_free(out);
        if (in) gpiod_line_settings_free(in);
        if (!ok) {
            close();
            return fail(error, "cannot request GPIO lines on " + chipPath(spec_));
        }
        return true;
    }

    void close() override {
        if (request_) gpiod_line_request_release(request_);
        if (chip_) gpiod_chip_close(chip_);
        request_ = nullptr;
        chip_ = nullptr;
    }

    std::optional<gpio::Inputs> readInputs() override {
        if (!request_) return std::nullopt;
        auto door = gpiod_line_request_get_value(request_, gpio::kLineDoor);
        auto estop = gpiod_line_request_get_value(request_, gpio::kLineEstop);
        if (door == GPIOD_LINE_VALUE_ERROR || estop == GPIOD_LINE_VALUE_ERROR) return std::nullopt;
        gpio::Inputs in;
        in.doorOpen = door == GPIOD_LINE_VALUE_ACTIVE;
        in.estopPressed = estop == GPIOD_LINE_VALUE_ACTIVE;
        return in;
    }

    bool writeOutputs(const gpio::Outputs& o) override {
        if (!request_) return false;
        auto v = [](bool b) { return b ? GPIOD_LINE_VALUE_ACTIVE : GPIOD_LINE_VALUE_INACTIVE; };
        return gpiod_line_request_set_value(request_, gpio::kLineLock, v(o.lock)) == 0 &&
               gpiod_line_request_set_value(request_, gpio::kLineGreen, v(o.green)) == 0 &&
               gpiod_line_request_set_value(request_, gpio::kLineAmber, v(o.amber)) == 0 &&
               gpiod_line_request_set_value(request_, gpio::kLineRed, v(o.red)) == 0;
    }

private:
    static bool fail(std::string* error, const std::string& msg) {
        if (error) *error = msg + " (gpio-sim set up? permissions?)";
        return false;
    }
    std::string spec_;
    gpiod_chip* chip_ = nullptr;
    gpiod_line_request* request_ = nullptr;
};

#else
// -----------------------------------------------------------------------------
// libgpiod v1 (Ubuntu 24.04 ships 1.6). One gpiod_line per line.
// -----------------------------------------------------------------------------
class LibgpiodBackend : public IGpioBackend {
public:
    explicit LibgpiodBackend(std::string spec) : spec_(std::move(spec)) {}
    ~LibgpiodBackend() override { close(); }

    bool open(std::string* error) override {
        close();
        chip_ = gpiod_chip_open(chipPath(spec_).c_str());
        if (!chip_) return fail(error, "cannot open " + chipPath(spec_));
        for (unsigned i = 0; i < gpio::kLineCount; ++i) {
            lines_[i] = gpiod_chip_get_line(chip_, i);
            if (!lines_[i]) return fail(error, "chip has fewer than 6 lines");
            const bool isInput = (i == gpio::kLineDoor || i == gpio::kLineEstop);
            const int rc = isInput ? gpiod_line_request_input(lines_[i], "chamberctl")
                                   : gpiod_line_request_output(lines_[i], "chamberctl", 0);
            if (rc != 0) return fail(error, "cannot request line " + std::to_string(i));
        }
        return true;
    }

    void close() override {
        if (chip_) gpiod_chip_close(chip_);   // also releases all requested lines
        chip_ = nullptr;
        for (auto& l : lines_) l = nullptr;
    }

    std::optional<gpio::Inputs> readInputs() override {
        if (!chip_) return std::nullopt;
        const int door = gpiod_line_get_value(lines_[gpio::kLineDoor]);
        const int estop = gpiod_line_get_value(lines_[gpio::kLineEstop]);
        if (door < 0 || estop < 0) return std::nullopt;
        gpio::Inputs in;
        in.doorOpen = door == 1;
        in.estopPressed = estop == 1;
        return in;
    }

    bool writeOutputs(const gpio::Outputs& o) override {
        if (!chip_) return false;
        return gpiod_line_set_value(lines_[gpio::kLineLock], o.lock) == 0 &&
               gpiod_line_set_value(lines_[gpio::kLineGreen], o.green) == 0 &&
               gpiod_line_set_value(lines_[gpio::kLineAmber], o.amber) == 0 &&
               gpiod_line_set_value(lines_[gpio::kLineRed], o.red) == 0;
    }

private:
    bool fail(std::string* error, const std::string& msg) {
        close();
        if (error) *error = msg + " (gpio-sim set up? permissions?)";
        return false;
    }
    std::string spec_;
    gpiod_chip* chip_ = nullptr;
    gpiod_line* lines_[gpio::kLineCount] = {};
};
#endif // GPIOD_V2
#endif // HAVE_LIBGPIOD

} // namespace

GpioDevice::~GpioDevice() { close(); }

bool GpioDevice::open(std::string* error) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (backend_) backend_->close();
    backend_.reset();

    std::unique_ptr<IGpioBackend> b;
    if (spec_.rfind("file:", 0) == 0) {
        b = std::make_unique<FileGpioBackend>(spec_.substr(5));
    } else {
#ifdef HAVE_LIBGPIOD
        b = std::make_unique<LibgpiodBackend>(spec_);
#else
        if (error) *error = "real GPIO '" + spec_ + "' needs a Linux build with libgpiod; use file:/path";
        return false;
#endif
    }
    if (!b->open(error)) return false;
    backend_ = std::move(b);
    outputs_ = gpio::Outputs{};      // everything off: unlocked, lights dark
    return writeLocked();
}

void GpioDevice::close() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (backend_) {
        outputs_ = gpio::Outputs{};  // leave the door unlocked when we go away
        backend_->writeOutputs(outputs_);
        backend_->close();
    }
    backend_.reset();
}

bool GpioDevice::isOpen() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return backend_ != nullptr;
}

std::optional<gpio::Inputs> GpioDevice::readInputs() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!backend_) return std::nullopt;
    return backend_->readInputs();
}

bool GpioDevice::writeLocked() { return backend_ && backend_->writeOutputs(outputs_); }

bool GpioDevice::setLock(bool locked) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!backend_) return false;
    if (outputs_.lock == locked) return true;   // cached: nothing to do
    outputs_.lock = locked;
    return writeLocked();
}

bool GpioDevice::setLights(const Lights& l) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!backend_) return false;
    if (outputs_.green == l.green && outputs_.amber == l.amber && outputs_.red == l.red) return true;
    outputs_.green = l.green;
    outputs_.amber = l.amber;
    outputs_.red = l.red;
    return writeLocked();
}

bool GpioDevice::lockState() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return outputs_.lock;
}

Lights GpioDevice::lights() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return {outputs_.green, outputs_.amber, outputs_.red};
}

SelfTestResult GpioDevice::selfTest() {
    SelfTestResult r;
    r.total = 4;
    auto in = readInputs();
    auto line = [&](bool ok, const std::string& text) {
        if (ok) ++r.ok;
        r.lines.push_back((ok ? "ok    " : "FAIL  ") + text);
    };
    line(in.has_value(), std::string("E7 door switch") + (in ? (in->doorOpen ? " (open)" : " (closed)") : ""));
    line(in.has_value(), std::string("E9 E-stop") + (in ? (in->estopPressed ? " (PRESSED)" : " (released)") : ""));

    // Outputs: write them (unchanged values are forced through) to prove the
    // line can be driven.
    bool outOk;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        outOk = writeLocked();
    }
    line(outOk, "E8 door lock");
    line(outOk, "E10 stack light");
    return r;
}
