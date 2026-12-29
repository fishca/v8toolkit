#pragma once

#include <cstddef>
#include <optional>
#include <string_view>

#include "v8/metadata/cf_text.h"

namespace v8::metadata::cf::external_form_detail {

/// Finds a top-level or nested group/page by its name in an external form
/// header using the name-index rule shared with the form payload editor.  The
/// platform-written records may carry an extra property block before the kind
/// and name, so the old fixed offsets from v0.49 do not find them.
std::optional<std::size_t> externalFormGroupIndex(const TextNode& header,
                                                  std::u16string_view name);

/// Index of the item counter of the form's top-level container.  Before the
/// first button the platform keeps a header record `{..., 6 interface pairs,
/// 1, ...}`; the standalone command bar is its anchor and the counter follows
/// it.  The helper is shared by the field and table inserters, whose old
/// "Основная group minus two" guess broke as soon as the form had another
/// element before the group.
bool externalFormTopLevelCountIndex(const TextNode& header, std::size_t* countIndex);

} // namespace v8::metadata::cf::external_form_detail
