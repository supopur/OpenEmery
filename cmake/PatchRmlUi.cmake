# Changes to RmlUi 6.3, run in its source folder. Running it again changes nothing. After a change here,
# raise REVISION in cmake/Dependencies.cmake, or existing build folders keep the old source.

# In conditions of pages, text is true unless it is empty, "0" or "false", as people who write
# JavaScript expect (data-if="message"). RmlUi 6.3 takes only "1" and "true".
foreach(file Source/Core/DataExpression.cpp Source/Core/DataViewDefault.cpp)
  file(READ "${file}" text)
  string(REGEX REPLACE "([A-Za-z_]+)\\.Get<bool>\\(\\)"
    "\\1.Get<bool>(\\1.GetType() == Variant::STRING && !\\1.Get<String>().empty())" patched "${text}")
  if(NOT patched STREQUAL text)
    file(WRITE "${file}" "${patched}")
  endif()
endforeach()

# CSS grid. The layout is src/webui/rmlui/GridFormattingContext.cpp, which cmake/Dependencies.cmake adds
# to RmlUi's library; here are its properties and the places that choose a layout.
function(insert where file anchor added)
  string(REPLACE "@" ";" anchor "${anchor}") # so the texts below hold no list separators
  string(REPLACE "@" ";" added "${added}")
  file(READ "${file}" text)
  string(FIND "${text}" "${added}" done)
  if(NOT done EQUAL -1)
    return()
  endif()
  string(FIND "${text}" "${anchor}" first)
  string(FIND "${text}" "${anchor}" last REVERSE)
  if(first EQUAL -1 OR NOT first EQUAL last)
    message(FATAL_ERROR "PatchRmlUi: '${anchor}' is not once in ${file}")
  endif()
  if(where STREQUAL "after")
    string(REPLACE "${anchor}" "${anchor}${added}" text "${text}")
  else()
    string(REPLACE "${anchor}" "${added}${anchor}" text "${text}")
  endif()
  file(WRITE "${file}" "${text}")
endfunction()

set(core Source/Core)
set(layout Source/Core/Layout)
insert(after Include/RmlUi/Core/ID.h "FlexFlow," " GridColumn, GridRow, GridArea, GridTemplate, PlaceItems, PlaceContent, PlaceSelf,")
insert(after Include/RmlUi/Core/ID.h "JustifyContent,"
  " JustifyItems, JustifySelf, GridTemplateColumns, GridTemplateRows, GridTemplateAreas, GridAutoColumns, GridAutoRows,
	GridAutoFlow, GridColumnStart, GridColumnEnd, GridRowStart, GridRowEnd,")
insert(after Include/RmlUi/Core/StyleTypes.h "TableCell" ", Grid, InlineGrid")

insert(after ${core}/StyleSheetSpecification.cpp "#include \"PropertyParserRatio.h\"" "\n#include \"GridFormattingContext.h\"")
insert(after ${core}/StyleSheetSpecification.cpp "PropertyParserRatio ratio = PropertyParserRatio()@"
  "\n	PropertyParserGridTracks grid_tracks@\n	PropertyParserGridAreas grid_areas@\n	PropertyParserGridLine grid_line@\n	PropertyParserGridFlow grid_flow@")
insert(after ${core}/StyleSheetSpecification.cpp "RegisterParser(\"ratio\", &default_parsers->ratio)@"
  "\n	RegisterParser(\"grid_tracks\", &default_parsers->grid_tracks)@
	RegisterParser(\"grid_areas\", &default_parsers->grid_areas)@
	RegisterParser(\"grid_line\", &default_parsers->grid_line)@
	RegisterParser(\"grid_flow\", &default_parsers->grid_flow)@")
insert(after ${core}/StyleSheetSpecification.cpp "table-column-group, table-cell" ", grid, inline-grid")
# The names browsers have besides the flex- ones.
insert(after ${core}/StyleSheetSpecification.cpp
  "\"align-content\", \"stretch\", false, true).AddParser(\"keyword\", \"flex-start, flex-end, center, space-between, space-around, space-evenly, stretch"
  ", start=0, end=1, normal=6")
insert(after ${core}/StyleSheetSpecification.cpp
  "\"align-items\", \"stretch\", false, true).AddParser(\"keyword\", \"flex-start, flex-end, center, baseline, stretch"
  ", start=0, end=1, normal=4")
insert(after ${core}/StyleSheetSpecification.cpp
  "\"align-self\", \"auto\", false, true).AddParser(\"keyword\", \"auto, flex-start, flex-end, center, baseline, stretch"
  ", start=1, end=2, normal=5")
insert(after ${core}/StyleSheetSpecification.cpp
  "\"justify-content\", \"flex-start\", false, true).AddParser(\"keyword\", \"flex-start, flex-end, center, space-between, space-around, space-evenly"
  ", stretch=6, normal=6, start=0, end=1")
insert(before ${core}/StyleSheetSpecification.cpp "// Internationalization properties (internal)"
  "// Grid
	RegisterProperty(PropertyId::JustifyItems, \"justify-items\", \"stretch\", false, true).AddParser(\"keyword\", \"flex-start, flex-end, center, baseline, stretch, start=0, end=1, left=0, right=1, normal=4\")@
	RegisterProperty(PropertyId::JustifySelf, \"justify-self\", \"auto\", false, true).AddParser(\"keyword\", \"auto, flex-start, flex-end, center, baseline, stretch, start=1, end=2, left=1, right=2, normal=5\")@
	RegisterProperty(PropertyId::GridTemplateColumns, \"grid-template-columns\", \"none\", false, true).AddParser(\"grid_tracks\")@
	RegisterProperty(PropertyId::GridTemplateRows, \"grid-template-rows\", \"none\", false, true).AddParser(\"grid_tracks\")@
	RegisterProperty(PropertyId::GridTemplateAreas, \"grid-template-areas\", \"none\", false, true).AddParser(\"grid_areas\")@
	RegisterProperty(PropertyId::GridAutoColumns, \"grid-auto-columns\", \"auto\", false, true).AddParser(\"grid_tracks\")@
	RegisterProperty(PropertyId::GridAutoRows, \"grid-auto-rows\", \"auto\", false, true).AddParser(\"grid_tracks\")@
	RegisterProperty(PropertyId::GridAutoFlow, \"grid-auto-flow\", \"row\", false, true).AddParser(\"grid_flow\")@
	RegisterProperty(PropertyId::GridColumnStart, \"grid-column-start\", \"auto\", false, true).AddParser(\"grid_line\")@
	RegisterProperty(PropertyId::GridColumnEnd, \"grid-column-end\", \"auto\", false, true).AddParser(\"grid_line\")@
	RegisterProperty(PropertyId::GridRowStart, \"grid-row-start\", \"auto\", false, true).AddParser(\"grid_line\")@
	RegisterProperty(PropertyId::GridRowEnd, \"grid-row-end\", \"auto\", false, true).AddParser(\"grid_line\")@
	RegisterShorthand(ShorthandId::GridColumn, \"grid-column\", \"grid-column-start, grid-column-end\", ShorthandType::FallThrough)@
	RegisterShorthand(ShorthandId::GridRow, \"grid-row\", \"grid-row-start, grid-row-end\", ShorthandType::FallThrough)@
	RegisterShorthand(ShorthandId::GridArea, \"grid-area\", \"grid-row-start, grid-column-start, grid-row-end, grid-column-end\", ShorthandType::FallThrough)@
	RegisterShorthand(ShorthandId::GridTemplate, \"grid-template\", \"grid-template-rows, grid-template-columns\", ShorthandType::FallThrough)@
	RegisterShorthand(ShorthandId::PlaceItems, \"place-items\", \"align-items, justify-items\", ShorthandType::Replicate)@
	RegisterShorthand(ShorthandId::PlaceContent, \"place-content\", \"align-content, justify-content\", ShorthandType::Replicate)@
	RegisterShorthand(ShorthandId::PlaceSelf, \"place-self\", \"align-self, justify-self\", ShorthandType::Replicate)@

	")

# Areas are several quoted texts, and the grid's shorthands have slashes.
insert(before ${core}/PropertySpecification.cpp "#include \"PropertyShorthandDefinition.h\"" "#include \"GridFormattingContext.h\"\n")
insert(before ${core}/PropertySpecification.cpp "// Parse as a single property."
  "if (property_id == PropertyId::GridTemplateAreas && GetProperty(property_id))
	{
		Property areas(property_value, Unit::VAR_EXPRESSION)@
		if (property_value.find(\"var(\") == String::npos && !GetProperty(property_id)->ParseValue(areas, property_value))
			return false@
		dictionary.SetProperty(property_id, areas)@
		return true@
	}
	")
insert(before ${core}/PropertySpecification.cpp
  "// Handle the special behavior of the flex shorthand first, otherwise it acts like 'FallThrough'."
  "if (shorthand_id >= ShorthandId::GridColumn && shorthand_id <= ShorthandId::GridTemplate)
	{
		const auto& items = shorthand_definition->items@
		StringList parts@
		if (!SplitGridShorthand(shorthand_id == ShorthandId::GridTemplate, property_value, items.size(), parts))
			return false@
		for (size_t i = 0@ i < items.size()@ i++)
		{
			Property part@
			if (!items[i].property_definition->ParseValue(part, parts[i]))
				return false@
			dictionary.SetProperty(items[i].property_id, part)@
		}
		return true@
	}
	")
insert(after ${core}/ElementStyle.cpp "case PropertyId::JustifyContent:"
  "
	case PropertyId::JustifyItems:
	case PropertyId::JustifySelf:
	case PropertyId::GridTemplateColumns:
	case PropertyId::GridTemplateRows:
	case PropertyId::GridTemplateAreas:
	case PropertyId::GridAutoColumns:
	case PropertyId::GridAutoRows:
	case PropertyId::GridAutoFlow:
	case PropertyId::GridColumnStart:
	case PropertyId::GridColumnEnd:
	case PropertyId::GridRowStart:
	case PropertyId::GridRowEnd:")

insert(after ${core}/Element.cpp "bool is_flex_container = (GetDisplay() == Style::Display::Flex"
  " || GetDisplay() == Style::Display::Grid || GetDisplay() == Style::Display::InlineGrid")
insert(before ${core}/Element.cpp "case Display::Flex:" "case Display::Grid:\n		")
insert(before ${core}/Element.cpp "case Display::InlineFlex:" "case Display::InlineGrid:\n		")
insert(after ${layout}/FormattingContext.h "	Flex," "\n	Grid,")
insert(after ${layout}/FormattingContext.cpp "#include \"FlexFormattingContext.h\"" "\n#include \"GridFormattingContext.h\"")
insert(before ${layout}/FormattingContext.cpp "if (display == Display::Flex || display == Display::InlineFlex)"
  "if (display == Display::Grid || display == Display::InlineGrid)
		type = FormattingContextType::Grid@
	else ")
insert(after ${layout}/FormattingContext.cpp "element->GetParentNode()->GetDisplay() == Display::Flex"
  " || element->GetParentNode()->GetDisplay() == Display::Grid || element->GetParentNode()->GetDisplay() == Display::InlineGrid")
insert(before ${layout}/FormattingContext.cpp "case FormattingContextType::Flex:"
  "case FormattingContextType::Grid: return GridFormattingContext::Format(parent_container, element, override_initial_box)@\n	")
insert(after ${layout}/LayoutDetails.cpp "computed.display() == Style::Display::InlineFlex"
  " || computed.display() == Style::Display::InlineGrid")
insert(before ${layout}/BlockFormattingContext.cpp "case Style::Display::Flex:" "case Style::Display::Grid:\n	")
insert(before ${layout}/BlockFormattingContext.cpp "case Style::Display::InlineFlex:" "case Style::Display::InlineGrid:\n	")
insert(after ${layout}/ContainerBox.cpp "#include \"FlexFormattingContext.h\"" "\n#include \"GridFormattingContext.h\"")
insert(before ${layout}/ContainerBox.cpp "return FlexFormattingContext::GetMaxContentSize(element).x"
  "if (element->GetDisplay() == Style::Display::Grid || element->GetDisplay() == Style::Display::InlineGrid)
		return GridFormattingContext::GetMaxContentSize(element).x@
	")
