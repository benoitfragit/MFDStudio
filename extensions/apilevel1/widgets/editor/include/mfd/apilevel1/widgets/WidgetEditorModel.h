#pragma once
/** @file @brief Transactional widget authoring operations, independent of ImGui. */
#include "mfd/model/PageDefinition.h"
#include "mfd/apilevel1/widgets/WidgetModel.h"
namespace mfd::api1
{
class WidgetEditorModel final
{
public:
    static WidgetInstance* Find(PageDefinition& page, std::string_view id) noexcept;
    static const WidgetInstance* Find(const PageDefinition& page, std::string_view id) noexcept;
    static std::string UniqueId(const PageDefinition& page, std::string_view base);
    static std::string Insert(PageDefinition& page, std::shared_ptr<const WidgetDefinition> definition,
                              std::string reference, std::string_view parent, std::string& error);
    /**
     * @brief Inserts one instance so that it appears at a page-space point, for example a drop position.
     * @param page Page changed only when the insertion and the placement both succeed.
     * @param definition Shared definition referenced by the new instance.
     * @param reference Definition path relative to the page JSON.
     * @param parent Target container id, or empty for the Page root.
     * @param pagePoint Point in page logical coordinates where the instance center must land; must be finite.
     * @param error Reason when the insertion is refused. A successful insertion leaves it empty: the
     *        text of an earlier call is cleared.
     * @return The new instance id, or an empty string when nothing was inserted.
     * @note The operation is transactional. At the Page root and under a Canvas or Overlay parent the
     *       point is converted to the parent-relative authored position, then the layout is resolved
     *       again and the insertion succeeds only when the instance center is on the point. "On the
     *       point" means within 0.00001 on each axis, multiplied by the largest absolute coordinate of
     *       the point and of the center before the move on that axis when that coordinate exceeds one.
     *       A far coordinate on one axis does not widen the tolerance of the other.
     * @note A target whose own position, size or scroll offset follows its content (for example a
     *       fit-content Canvas that its parent holds by an edge, a proportional chain under a
     *       fit-content ancestor, a scroll offset authored beyond the content) moves with the instance.
     *       The move is then repeated by the remaining distance, at most four times.
     * @note A fit-content Canvas is held by an edge along the direction of a Linear parent, across it
     *       when that parent is aligned Start or End, and on each axis a Grid cell aligns Start or End.
     *       On such an axis a drop is refused when the instance would not fit inside the current bounds
     *       of that Canvas, which it then resizes, and placed when it fits.
     * @note When the point cannot be honoured (layout that cannot be evaluated, position outside the
     *       authored coordinate range, center still off the point after those corrective moves) the
     *       page is left exactly as it was and no instance is inserted.
     * @note A parent layout that owns the position (Linear, Grid) keeps its own placement: the instance
     *       is inserted at the position that layout computes, which is a success. A point the instance
     *       already occupies is a success too.
     */
    static std::string Insert(PageDefinition& page, std::shared_ptr<const WidgetDefinition> definition,
                              std::string reference, std::string_view parent, Vec2 pagePoint, std::string& error);
    static std::string Duplicate(PageDefinition& page, std::string_view id, std::string& error);
    static bool Remove(PageDefinition& page, std::string_view id, std::string& error);
    static bool Replace(PageDefinition& page, std::string_view previousId, WidgetInstance replacement,
                        std::string_view parent, const ContainerChildPlacement* placement, std::string& error);
    /** @brief Applies a page-space drag to the initial instance, respecting parent layout constraints.
     * @param page Page changed only after validation succeeds.
     * @param initial Instance captured when the gesture starts.
     * @param delta Total pointer displacement in page coordinates.
     * @param resize True for a bottom-right corner resize around the instance center.
     * @param error Reason when the gesture is invalid or controlled by parent layout.
     * @return True when an authored geometry change was committed.
     */
    static bool ApplyGesture(PageDefinition& page, const WidgetInstance& initial, Vec2 delta,
                             bool resize, std::string& error);
    static bool ReplaceDefinition(MfdDocument& document, std::shared_ptr<const WidgetDefinition> replacement,
                                  std::string& error);
    static std::shared_ptr<const WidgetDefinition> CreateDefinition(std::filesystem::path file,
                                                                   std::string id, WidgetType type);
};
}
