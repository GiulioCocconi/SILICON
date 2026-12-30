/// Errors, validation and metadata used by the worksheet reader.
#pragma once

#include <expected>
#include <optional>
#include <string>
#include <vector>

namespace qicad {

    /// Category of a failure.  The accompanying Error::message carries the
    /// location (a JSON Pointer where applicable) and a human-readable detail.
    enum class ErrorCode {
        IoError,               ///< A file could not be opened, read, written or renamed.
        InvalidJson,           ///< The text is not syntactically valid JSON.
        InvalidSyntax,         ///< The text is not syntactically valid (S-expression documents).
        DuplicateKey,          ///< A JSON object contains the same member name more than once.
        TypeMismatch,          ///< A value does not have the JSON type the format requires.
        MissingRequiredField,  ///< A member the format requires is absent.
        OutOfRange,            ///< A number lies outside its permitted range, or is not finite.
        InvalidValue,          ///< A value has the right type but is not permitted (bad enum string, malformed UUID, ...).
        InvalidDimensions,     ///< An array does not have the required number of elements.
        DuplicateEntry,        ///< Two entries that must be unique share an identity.
        UnsupportedVersion,    ///< A schema version is newer than this library understands.
        ConversionRefused,     ///< Old-format data cannot be converted faithfully to the current format.
        InvalidEncoding,       ///< A string or member name is not valid UTF-8.
        InvalidFileName,       ///< A path does not carry the extension the file type requires.
        InvalidArgument,       ///< An option or argument passed to the library is not valid.
        FontNotFound,          ///< No font with the requested face name could be found.
        RenderingFailed,       ///< Text could not be laid out in a font (a missing glyph, an unreadable font, ...).
        DocumentChanged,       ///< A document changed while work derived from it was in progress, so the work was abandoned.
        NetworkError,          ///< A file could not be downloaded, or a repository cloned.
        InvalidArchive,        ///< An archive or compressed file could not be unpacked.
        NotALibrary,           ///< What was to be installed as a library holds none that can be read.
    };

    /// An error: what kind of problem occurred and a detailed description.
    struct Error {
        ErrorCode code{};     ///< What kind of problem it is.
        std::string message;  ///< What went wrong, for a person to read.

        friend bool operator==(const Error&, const Error&) = default;
    };

    /// Result of a fallible operation.
    template <class T>
    using Result = std::expected<T, Error>;

    /// How strictly a document is checked.
    enum class Validation {
        /// Any invalid value fails the whole operation with an Error.
        Strict,
        /// Invalid values are reported as diagnostics. Unrecognized members are
        /// retained by the model. Structural failures still fail.
        Lenient,
    };

    template <class T>
    struct ReadResult {
        T value;                         ///< The document read.
        std::vector<Error> diagnostics;  ///< What was read past, or could not be done.
    };

    /// The program that produced an S-expression document: `(generator NAME)`
    /// and, in formats that have it, `(generator_version VERSION)`.
    struct Generator {
        std::string name;                    ///< The program's name.
        std::optional<std::string> version;  ///< The program's version.

        friend bool operator==(const Generator&, const Generator&) = default;
    };

}  // namespace qicad
