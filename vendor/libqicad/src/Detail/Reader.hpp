/// The libqicad validation context used by the worksheet binder.
#pragma once

#include <optional>
#include <string_view>
#include <utility>
#include <vector>

#include "QiCad/Common.hpp"

namespace qicad::detail {

    bool isValidUtf8(std::string_view text) noexcept;

    /// How a document is being read: strictly or leniently, and what was found wrong so far.
    class ParseContext {
    public:
        /// A context that reads as `validation` says.
        explicit ParseContext(Validation validation) : _validation(validation) {}

        /// Whether reading goes on past what is wrong.
        [[nodiscard]] bool lenient() const noexcept { return _validation == Validation::Lenient; }

        /// Whether reading has failed, so is to stop.
        [[nodiscard]] bool failed() const noexcept { return _fatal.has_value(); }

        /// Records what is wrong at `path`: a diagnostic when lenient, and the failure otherwise.
        void report(ErrorCode code, std::string_view path, std::string_view detail);
        /// The error reading failed with, if it did.
        [[nodiscard]] const std::optional<Error>& fatal() const noexcept { return _fatal; }

        /// Takes the diagnostics recorded so far.
        [[nodiscard]] std::vector<Error> takeDiagnostics() { return std::move(_diagnostics); }

    private:
        Validation _validation;
        std::optional<Error> _fatal;
        std::vector<Error> _diagnostics;
    };

}  // namespace qicad::detail
