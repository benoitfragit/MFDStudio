/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
#pragma once

/**
 * @file
 * @brief Budget-explicit entry points of the services that read the asset reference index without
 * being a global rename.
 *
 * @details The public services are these functions with the default `AssetTreeScanBudget`. Tests pass
 * a small budget, so the behaviour on a scan cut short is exercised on a handful of files.
 */

#include "EditorPageImportService.h"
#include "EditorReticleUsageHighlightService.h"
#include "internal/EditorAssetTreeScanBudget.h"

namespace editor::internal
{
/**
 * @brief Plans one page import with an explicit scan budget.
 * @param loaded Current authored window and document state.
 * @param files Current authored file layout tracked by the editor.
 * @param request Requested import inputs.
 * @param widgetProbe Capability probe of the service; may be empty.
 * @param budget Bounds of the scan of the source asset tree.
 * @return The plan `PageImportService::BuildPlan` returns for the same inputs under @p budget.
 * @note A page that references reticle templates is refused, with the scan error as the reason,
 * when the scan did not cover the whole source tree: its templates are resolved from the index, and
 * a template the scan did not reach would otherwise be reported as missing.
 */
[[nodiscard]] PageImportPlan BuildPageImportPlan(const mfd::LoadedWindowConfiguration& loaded,
                                                 const EditorFileLayout& files,
                                                 const PageImportRequest& request,
                                                 const WidgetCapabilityProbe& widgetProbe,
                                                 const AssetTreeScanBudget& budget);

/**
 * @brief Computes the usages of one reticle template with an explicit scan budget.
 * @param loaded Current authored window and document state.
 * @param files Current authored file layout tracked by the editor.
 * @param request Selected template id plus asset-root scan options.
 * @param budget Bounds of the scan of the asset tree.
 * @return The result `ReticleUsageHighlightService::BuildHighlight` returns for the same inputs under
 * @p budget; `incomplete` is set when the scan did not cover the whole tree.
 */
[[nodiscard]] ReticleUsageHighlightResult BuildReticleUsageHighlight(const mfd::LoadedWindowConfiguration& loaded,
                                                                    const EditorFileLayout& files,
                                                                    const ReticleUsageHighlightRequest& request,
                                                                    const AssetTreeScanBudget& budget);
} // namespace editor::internal
