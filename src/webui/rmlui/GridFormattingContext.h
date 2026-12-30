#pragma once
// CSS grid for RmlUi 6.3, which has none. Built into RmlUi itself: cmake/Dependencies.cmake adds this
// file to its library and cmake/PatchRmlUi.cmake adds the properties and calls it. So it uses RmlUi's
// private headers. What works: docs/modding/html-ui.md "Grid".

#include "FormattingContext.h"
#include "RmlUi/Core/PropertyParser.h"
#include "RmlUi/Core/Types.h"

namespace Rml {

class Box;
class ContainerBox;
class LayoutBox;

class GridFormattingContext final : public FormattingContext {
  public:
    static UniquePtr<LayoutBox> Format(ContainerBox* parent_container, Element* element,
                                       const Box* override_initial_box);
    static Vector2f GetMaxContentSize(Element* element);
};

// grid-column, grid-row, grid-area and grid-template: the values of the longhands, in their order.
// False: not valid.
bool SplitGridShorthand(bool is_template, const String& value, size_t count, StringList& out);

// Each keeps the text of a valid value; the layout reads it again.
class PropertyParserGridTracks final : public PropertyParser {
  public:
    bool ParseValue(Property& property, const String& value, const ParameterMap& parameters) const override;
};
class PropertyParserGridAreas final : public PropertyParser {
  public:
    bool ParseValue(Property& property, const String& value, const ParameterMap& parameters) const override;
};
class PropertyParserGridFlow final : public PropertyParser {
  public:
    bool ParseValue(Property& property, const String& value, const ParameterMap& parameters) const override;
};
class PropertyParserGridLine final : public PropertyParser {
  public:
    bool ParseValue(Property& property, const String& value, const ParameterMap& parameters) const override;
};

} // namespace Rml
