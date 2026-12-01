#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "v8/storage/container.h"

namespace v8::storage {

/// One element of a container being built.
struct ContainerWriteElement {
    std::u16string name;
    /// Payload as it must be seen by the reader (before compression).
    std::vector<std::uint8_t> payload;
    /// Wrap the payload into a raw DEFLATE stream: this is how 1C stores the
    /// metadata texts inside `.cf` and the module bodies inside `CONFIG`.
    bool compress = false;
};

/// Builds a `1C:V8` container of the requested layout from scratch: header,
/// element table, element headers and one-block payloads.
///
/// The writer is the counterpart of `Container` and is deliberately narrow: it
/// writes no nested containers, no free space and no multi-page chains.  That
/// covers every blob this project replaces — metadata texts, module bodies and
/// `versions` — while the platform rewrites the rest itself (ADR-0040).
std::vector<std::uint8_t> buildContainer(ContainerFormat format,
                                         const std::vector<ContainerWriteElement>& elements,
                                         std::u16string* error);

} // namespace v8::storage
