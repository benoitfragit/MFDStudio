/*
 * This file is part of MFDStudio.
 * Project author: Benoit Fra
 * Repository: https://github.com/benoitfragit/MFDStudio
 */
/**
 * @file
 * @brief GoogleTest coverage for Protocol Buffers command payload validation.
 */

#include <gtest/gtest.h>

#include <limits>
#include <future>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "mfd/control/CommandTypes.h"
#include "mfd_commands.pb.h"
#include "CommandSerialization.h"
#include <google/protobuf/util/message_differencer.h>

namespace
{
std::optional<mfd::CommandBatch> DeserializeEnvelope(const mfd::transport::CommandEnvelope& envelope,
                                                     std::string* error = nullptr)
{
    std::string payload;
    if (!envelope.SerializeToString(&payload))
    {
        return std::nullopt;
    }

    return mfd::DeserializeCommandBatch(payload, error);
}
} // namespace

TEST(CommandTypesTests, DeserializeUserCommandsRejectsEmptyPayload)
{
    std::string error;
    const auto commands = mfd::DeserializeUserCommands(std::string_view {}, &error);

    EXPECT_FALSE(commands.has_value());
    EXPECT_EQ(error, "Protocol Buffers command payload is empty");
}

TEST(CommandTypesTests, DeserializeUserCommandsRejectsOversizedPayload)
{
    std::string error;
    const std::string oversized(1024U * 1024U + 1U, 'x');

    const auto commands = mfd::DeserializeUserCommands(oversized, &error);

    EXPECT_FALSE(commands.has_value());
    EXPECT_EQ(error, "Protocol Buffers command payload exceeds safety size limit");
}

TEST(CommandTypesTests, CommandBatchRoundTripsMappingHashAndGeneratedIds)
{
    mfd::PrimitivePatch primitivePatch;
    primitivePatch.text = "123";
    primitivePatch.fillColor = mfd::ColorRgba {1, 2, 3, 200};
    primitivePatch.filled = true;
    primitivePatch.lineStyle = mfd::LineStyle::Dashed;
    primitivePatch.points = std::vector<mfd::Vec2> {{-0.2f, 0.1f}, {0.0f, 0.25f}, {0.3f, -0.1f}};
    primitivePatch.closed = true;
    primitivePatch.segments = 48;
    primitivePatch.startAngleDegrees = -30.0f;
    primitivePatch.endAngleDegrees = 210.0f;
    primitivePatch.timeValue = mfd::TimeValue {2026, 6, 5, 14, 3, 9};
    primitivePatch.timeUtc = true;
    primitivePatch.timeFields = mfd::TimeFieldVisibility {true, true, true, true, true, false};

    mfd::ReticlePatch patch;
    patch.blinkTypeId = 44U;
    patch.scale = mfd::Vec2 {1.25f, 0.80f};
    patch.textsById.emplace(55U, "HDG");
    patch.letterSpacingsById.emplace(55U, 0.02f);
    patch.primitivePatchesById.emplace(55U, primitivePatch);

    mfd::CommandBatch batch;
    batch.sequence = 9U;
    batch.mappingHash = "deadbeef";
    batch.commands.push_back(mfd::UpdateReticleCommand {
        mfd::StaticReticleHandle {"Radar", "heading_box", 11U, 22U},
        patch});

    const std::string payload = mfd::SerializeCommandBatch(batch);
    const auto decoded = mfd::DeserializeCommandBatch(payload);

    ASSERT_TRUE(decoded.has_value());
    EXPECT_EQ(decoded->sequence, 9U);
    EXPECT_EQ(decoded->mappingHash, "deadbeef");
    ASSERT_EQ(decoded->commands.size(), 1U);

    const auto* update = std::get_if<mfd::UpdateReticleCommand>(&decoded->commands.front());
    ASSERT_NE(update, nullptr);
    EXPECT_TRUE(update->target.page.empty());
    EXPECT_TRUE(update->target.reticle.empty());
    EXPECT_EQ(update->target.pageId, 11U);
    EXPECT_EQ(update->target.reticleId, 22U);
    ASSERT_TRUE(update->patch.blinkTypeId.has_value());
    EXPECT_EQ(*update->patch.blinkTypeId, 44U);
    ASSERT_TRUE(update->patch.scale.has_value());
    EXPECT_FLOAT_EQ(update->patch.scale->x, 1.25f);
    EXPECT_FLOAT_EQ(update->patch.scale->y, 0.80f);
    EXPECT_EQ(update->patch.textsById.at(55U), "HDG");
    EXPECT_FLOAT_EQ(update->patch.letterSpacingsById.at(55U), 0.02f);
    ASSERT_EQ(update->patch.primitivePatchesById.size(), 1U);
    ASSERT_TRUE(update->patch.primitivePatchesById.at(55U).text.has_value());
    EXPECT_EQ(*update->patch.primitivePatchesById.at(55U).text, "123");
    ASSERT_TRUE(update->patch.primitivePatchesById.at(55U).fillColor.has_value());
    EXPECT_EQ(update->patch.primitivePatchesById.at(55U).fillColor->r, 1U);
    ASSERT_TRUE(update->patch.primitivePatchesById.at(55U).filled.has_value());
    EXPECT_TRUE(*update->patch.primitivePatchesById.at(55U).filled);
    ASSERT_TRUE(update->patch.primitivePatchesById.at(55U).lineStyle.has_value());
    EXPECT_EQ(*update->patch.primitivePatchesById.at(55U).lineStyle, mfd::LineStyle::Dashed);
    ASSERT_TRUE(update->patch.primitivePatchesById.at(55U).points.has_value());
    ASSERT_EQ(update->patch.primitivePatchesById.at(55U).points->size(), 3U);
    EXPECT_FLOAT_EQ(update->patch.primitivePatchesById.at(55U).points->at(1).y, 0.25f);
    ASSERT_TRUE(update->patch.primitivePatchesById.at(55U).closed.has_value());
    EXPECT_TRUE(*update->patch.primitivePatchesById.at(55U).closed);
    ASSERT_TRUE(update->patch.primitivePatchesById.at(55U).segments.has_value());
    EXPECT_EQ(*update->patch.primitivePatchesById.at(55U).segments, 48);
    ASSERT_TRUE(update->patch.primitivePatchesById.at(55U).startAngleDegrees.has_value());
    ASSERT_TRUE(update->patch.primitivePatchesById.at(55U).endAngleDegrees.has_value());
    EXPECT_FLOAT_EQ(*update->patch.primitivePatchesById.at(55U).startAngleDegrees, -30.0f);
    EXPECT_FLOAT_EQ(*update->patch.primitivePatchesById.at(55U).endAngleDegrees, 210.0f);
    ASSERT_TRUE(update->patch.primitivePatchesById.at(55U).timeValue.has_value());
    EXPECT_EQ(update->patch.primitivePatchesById.at(55U).timeValue->year, 2026);
    EXPECT_EQ(update->patch.primitivePatchesById.at(55U).timeValue->month, 6);
    EXPECT_EQ(update->patch.primitivePatchesById.at(55U).timeValue->day, 5);
    EXPECT_EQ(update->patch.primitivePatchesById.at(55U).timeValue->hour, 14);
    ASSERT_TRUE(update->patch.primitivePatchesById.at(55U).timeUtc.has_value());
    EXPECT_TRUE(*update->patch.primitivePatchesById.at(55U).timeUtc);
    ASSERT_TRUE(update->patch.primitivePatchesById.at(55U).timeFields.has_value());
    EXPECT_TRUE(update->patch.primitivePatchesById.at(55U).timeFields->year);
    EXPECT_FALSE(update->patch.primitivePatchesById.at(55U).timeFields->second);
}

TEST(CommandTypesTests, CommandBatchRoundTripsFragmentIdentity)
{
    mfd::CommandBatch batch;
    batch.sequence = 17U;
    batch.mappingHash = "map_hash";
    batch.fragment = mfd::CommandBatchFragment {101U, 202U, 303U, 4U, 9U};
    batch.commands.emplace_back(mfd::ResetWindowCommand {});

    const auto decoded = mfd::DeserializeCommandBatch(mfd::SerializeCommandBatch(batch));

    ASSERT_TRUE(decoded.has_value());
    ASSERT_TRUE(decoded->fragment.has_value());
    EXPECT_EQ(decoded->fragment->clientId, 101U);
    EXPECT_EQ(decoded->fragment->sessionEpoch, 202U);
    EXPECT_EQ(decoded->fragment->batchId, 303U);
    EXPECT_EQ(decoded->fragment->chunkIndex, 4U);
    EXPECT_EQ(decoded->fragment->chunkCount, 9U);
}

TEST(CommandTypesTests, SerializeCommandBatchRejectsLegacyNamedTargetsWithoutGeneratedIds)
{
    mfd::CommandBatch batch;
    batch.commands.push_back(mfd::UpdateReticleCommand {
        mfd::StaticReticleHandle {"Radar", "heading_box"},
        {}});

    EXPECT_THROW(mfd::SerializeCommandBatch(batch), std::runtime_error);
}

TEST(CommandTypesTests, DeserializeCommandBatchRejectsNonFinitePageViewValues)
{
    mfd::transport::CommandEnvelope envelope;
    auto* pageView = envelope.add_commands()->mutable_set_page_view();
    pageView->set_page_id(11U);
    pageView->mutable_center()->set_x(std::numeric_limits<float>::quiet_NaN());
    pageView->mutable_center()->set_y(0.0f);
    pageView->set_zoom(1.0f);

    std::string payload;
    ASSERT_TRUE(envelope.SerializeToString(&payload));

    std::string error;
    const auto decoded = mfd::DeserializeCommandBatch(payload, &error);

    EXPECT_FALSE(decoded.has_value());
    EXPECT_NE(error.find("finite"), std::string::npos);
}

TEST(CommandTypesTests, DeserializeCommandBatchRejectsExplicitUnspecifiedPrimitiveLineStyle)
{
    mfd::transport::CommandEnvelope envelope;
    auto* update = envelope.add_commands()->mutable_update_reticle();
    update->mutable_target()->set_page_id(11U);
    update->mutable_target()->set_reticle_id(22U);
    (*update->mutable_patch()->mutable_primitive_patches_by_id())[33U]
        .set_line_style(mfd::transport::PRIMITIVE_LINE_STYLE_UNSPECIFIED);

    std::string payload;
    ASSERT_TRUE(envelope.SerializeToString(&payload));

    std::string error;
    const auto decoded = mfd::DeserializeCommandBatch(payload, &error);

    EXPECT_FALSE(decoded.has_value());
    EXPECT_NE(error.find("UNSPECIFIED"), std::string::npos);
}

TEST(CommandTypesTests, DeserializeCommandBatchRejectsInvalidPrimitiveTimePatch)
{
    mfd::transport::CommandEnvelope envelope;
    auto* update = envelope.add_commands()->mutable_update_reticle();
    update->mutable_target()->set_page_id(11U);
    update->mutable_target()->set_reticle_id(22U);
    auto* primitivePatch = &(*update->mutable_patch()->mutable_primitive_patches_by_id())[33U];
    primitivePatch->mutable_time_value()->set_year(2026);
    primitivePatch->mutable_time_value()->set_month(2);
    primitivePatch->mutable_time_value()->set_day(30);

    std::string payload;
    ASSERT_TRUE(envelope.SerializeToString(&payload));

    std::string error;
    const auto decoded = mfd::DeserializeCommandBatch(payload, &error);

    EXPECT_FALSE(decoded.has_value());
    EXPECT_NE(error.find("day"), std::string::npos);
}

TEST(CommandTypesTests, DeserializeCommandBatchRejectsAmbiguousPrimitiveTimeBypassPatch)
{
    mfd::transport::CommandEnvelope envelope;
    auto* update = envelope.add_commands()->mutable_update_reticle();
    update->mutable_target()->set_page_id(11U);
    update->mutable_target()->set_reticle_id(22U);
    auto* primitivePatch = &(*update->mutable_patch()->mutable_primitive_patches_by_id())[33U];
    primitivePatch->mutable_time_value()->set_year(2026);
    primitivePatch->mutable_time_value()->set_month(6);
    primitivePatch->mutable_time_value()->set_day(5);
    primitivePatch->set_clear_time_value(true);

    std::string payload;
    ASSERT_TRUE(envelope.SerializeToString(&payload));

    std::string error;
    const auto decoded = mfd::DeserializeCommandBatch(payload, &error);

    EXPECT_FALSE(decoded.has_value());
    EXPECT_NE(error.find("set and clear"), std::string::npos);
}

TEST(CommandTypesTests, DeserializeCommandBatchRejectsHiddenPrimitiveTimeFields)
{
    mfd::transport::CommandEnvelope envelope;
    auto* update = envelope.add_commands()->mutable_update_reticle();
    update->mutable_target()->set_page_id(11U);
    update->mutable_target()->set_reticle_id(22U);
    (*update->mutable_patch()->mutable_primitive_patches_by_id())[33U].mutable_time_fields();

    std::string payload;
    ASSERT_TRUE(envelope.SerializeToString(&payload));

    std::string error;
    const auto decoded = mfd::DeserializeCommandBatch(payload, &error);

    EXPECT_FALSE(decoded.has_value());
    EXPECT_NE(error.find("at least one"), std::string::npos);
}

TEST(CommandTypesTests, DeserializeCommandBatchRejectsTooManyCommands)
{
    mfd::transport::CommandEnvelope envelope;
    for (std::size_t index = 0; index < 1025U; ++index)
    {
        envelope.add_commands()->mutable_reset_window();
    }

    std::string payload;
    ASSERT_TRUE(envelope.SerializeToString(&payload));

    std::string error;
    const auto decoded = mfd::DeserializeCommandBatch(payload, &error);

    EXPECT_FALSE(decoded.has_value());
    EXPECT_NE(error.find("CommandEnvelope.commands"), std::string::npos);
}

TEST(CommandTypesTests, DeserializeCommandBatchRejectsTooManyDynamicReticles)
{
    mfd::transport::CommandEnvelope envelope;
    auto* command = envelope.add_commands()->mutable_upsert_dynamic_reticles();
    command->set_page_id(11U);
    command->set_template_transport_id(55U);
    for (std::size_t index = 0; index < 4097U; ++index)
    {
        command->add_reticles()->set_runtime_reticle_id(static_cast<std::uint64_t>(index + 1U));
    }

    std::string payload;
    ASSERT_TRUE(envelope.SerializeToString(&payload));

    std::string error;
    const auto decoded = mfd::DeserializeCommandBatch(payload, &error);

    EXPECT_FALSE(decoded.has_value());
    EXPECT_NE(error.find("reticles"), std::string::npos);
}

TEST(CommandTypesTests, DeserializeCommandBatchRejectsOversizedPrimitivePointLists)
{
    mfd::transport::CommandEnvelope envelope;
    auto* update = envelope.add_commands()->mutable_update_reticle();
    update->mutable_target()->set_page_id(11U);
    update->mutable_target()->set_reticle_id(22U);
    auto* primitivePatch = &(*update->mutable_patch()->mutable_primitive_patches_by_id())[33U];
    for (std::size_t index = 0; index < 2049U; ++index)
    {
        auto* point = primitivePatch->add_points();
        point->set_x(static_cast<float>(index) * 0.01f);
        point->set_y(0.0f);
    }

    std::string payload;
    ASSERT_TRUE(envelope.SerializeToString(&payload));

    std::string error;
    const auto decoded = mfd::DeserializeCommandBatch(payload, &error);

    EXPECT_FALSE(decoded.has_value());
    EXPECT_NE(error.find("PrimitivePatch.points"), std::string::npos);
}

TEST(CommandTypesTests, DeserializeCommandBatchDecodesActivatePageCommand)
{
    mfd::transport::CommandEnvelope envelope;
    envelope.add_commands()->mutable_activate_page()->set_page_id(11U);

    const auto decoded = DeserializeEnvelope(envelope);

    ASSERT_TRUE(decoded.has_value());
    ASSERT_EQ(decoded->commands.size(), 1U);
    const auto* command = std::get_if<mfd::ActivatePageCommand>(&decoded->commands.front());
    ASSERT_NE(command, nullptr);
    EXPECT_EQ(command->pageId, 11U);
    EXPECT_TRUE(command->page.empty());
}

TEST(CommandTypesTests, DeserializeCommandBatchDecodesSetPageViewCommand)
{
    mfd::transport::CommandEnvelope envelope;
    auto* pageView = envelope.add_commands()->mutable_set_page_view();
    pageView->set_page_id(11U);
    pageView->mutable_center()->set_x(0.25f);
    pageView->mutable_center()->set_y(-0.5f);
    pageView->set_zoom(2.0f);

    const auto decoded = DeserializeEnvelope(envelope);

    ASSERT_TRUE(decoded.has_value());
    ASSERT_EQ(decoded->commands.size(), 1U);
    const auto* command = std::get_if<mfd::SetPageViewCommand>(&decoded->commands.front());
    ASSERT_NE(command, nullptr);
    EXPECT_EQ(command->pageId, 11U);
    EXPECT_FLOAT_EQ(command->view.center.x, 0.25f);
    EXPECT_FLOAT_EQ(command->view.center.y, -0.5f);
    EXPECT_FLOAT_EQ(command->view.zoom, 2.0f);
}

TEST(CommandTypesTests, DeserializeCommandBatchDecodesUpdateWindowDisplayCommand)
{
    mfd::transport::CommandEnvelope envelope;
    auto* patch = envelope.add_commands()->mutable_update_window_display()->mutable_patch();
    patch->set_invert_colors(true);
    patch->set_brightness(0.5f);
    patch->set_disabled(false);

    const auto decoded = DeserializeEnvelope(envelope);

    ASSERT_TRUE(decoded.has_value());
    ASSERT_EQ(decoded->commands.size(), 1U);
    const auto* command = std::get_if<mfd::UpdateWindowDisplayCommand>(&decoded->commands.front());
    ASSERT_NE(command, nullptr);
    ASSERT_TRUE(command->patch.invertColors.has_value());
    EXPECT_TRUE(*command->patch.invertColors);
    ASSERT_TRUE(command->patch.brightness.has_value());
    EXPECT_FLOAT_EQ(*command->patch.brightness, 0.5f);
    ASSERT_TRUE(command->patch.disabled.has_value());
    EXPECT_FALSE(*command->patch.disabled);
}

TEST(CommandTypesTests, DeserializeCommandBatchDecodesUpdateReticleCommand)
{
    mfd::transport::CommandEnvelope envelope;
    auto* update = envelope.add_commands()->mutable_update_reticle();
    update->mutable_target()->set_page_id(11U);
    update->mutable_target()->set_reticle_id(22U);
    auto* patch = update->mutable_patch();
    patch->set_visible(true);
    patch->set_blink_enabled(true);
    patch->set_blink_type_id(44U);
    patch->mutable_position()->set_x(0.1f);
    patch->mutable_position()->set_y(0.2f);
    patch->set_rotation_degrees(45.0f);
    patch->set_thickness(1.5f);
    patch->set_text("HDG");

    const auto decoded = DeserializeEnvelope(envelope);

    ASSERT_TRUE(decoded.has_value());
    ASSERT_EQ(decoded->commands.size(), 1U);
    const auto* command = std::get_if<mfd::UpdateReticleCommand>(&decoded->commands.front());
    ASSERT_NE(command, nullptr);
    EXPECT_EQ(command->target.pageId, 11U);
    EXPECT_EQ(command->target.reticleId, 22U);
    ASSERT_TRUE(command->patch.visible.has_value());
    EXPECT_TRUE(*command->patch.visible);
    ASSERT_TRUE(command->patch.blinkEnabled.has_value());
    EXPECT_TRUE(*command->patch.blinkEnabled);
    ASSERT_TRUE(command->patch.blinkTypeId.has_value());
    EXPECT_EQ(*command->patch.blinkTypeId, 44U);
    ASSERT_TRUE(command->patch.position.has_value());
    EXPECT_FLOAT_EQ(command->patch.position->x, 0.1f);
    EXPECT_FLOAT_EQ(command->patch.position->y, 0.2f);
    ASSERT_TRUE(command->patch.rotationDegrees.has_value());
    EXPECT_FLOAT_EQ(*command->patch.rotationDegrees, 45.0f);
    ASSERT_TRUE(command->patch.thickness.has_value());
    EXPECT_FLOAT_EQ(*command->patch.thickness, 1.5f);
    ASSERT_TRUE(command->patch.text.has_value());
    EXPECT_EQ(*command->patch.text, "HDG");
}

TEST(CommandTypesTests, DeserializeCommandBatchDecodesUpdateStrobeCommand)
{
    mfd::transport::CommandEnvelope envelope;
    auto* strobe = envelope.add_commands()->mutable_update_strobe();
    strobe->set_page_id(11U);
    strobe->set_strobe_id(7U);
    strobe->set_active(true);
    strobe->mutable_position()->set_x(0.3f);
    strobe->mutable_position()->set_y(-0.4f);

    const auto decoded = DeserializeEnvelope(envelope);

    ASSERT_TRUE(decoded.has_value());
    ASSERT_EQ(decoded->commands.size(), 1U);
    const auto* command = std::get_if<mfd::UpdateStrobeCommand>(&decoded->commands.front());
    ASSERT_NE(command, nullptr);
    EXPECT_EQ(command->pageId, 11U);
    EXPECT_EQ(command->strobeId, 7U);
    ASSERT_TRUE(command->active.has_value());
    EXPECT_TRUE(*command->active);
    ASSERT_TRUE(command->position.has_value());
    EXPECT_FLOAT_EQ(command->position->x, 0.3f);
    EXPECT_FLOAT_EQ(command->position->y, -0.4f);
}

TEST(CommandTypesTests, DeserializeCommandBatchDecodesUpsertDynamicReticleCommand)
{
    mfd::transport::CommandEnvelope envelope;
    auto* upsert = envelope.add_commands()->mutable_upsert_dynamic_reticle();
    upsert->mutable_target()->set_page_id(11U);
    upsert->mutable_target()->set_runtime_reticle_id(99U);
    upsert->set_template_transport_id(55U);
    upsert->mutable_patch()->set_visible(true);

    const auto decoded = DeserializeEnvelope(envelope);

    ASSERT_TRUE(decoded.has_value());
    ASSERT_EQ(decoded->commands.size(), 1U);
    const auto* command = std::get_if<mfd::UpsertDynamicReticleCommand>(&decoded->commands.front());
    ASSERT_NE(command, nullptr);
    EXPECT_EQ(command->target.pageId, 11U);
    EXPECT_EQ(command->target.runtimeReticleId, 99U);
    EXPECT_EQ(command->templateTransportId, 55U);
    ASSERT_TRUE(command->patch.visible.has_value());
    EXPECT_TRUE(*command->patch.visible);
}

TEST(CommandTypesTests, DeserializeCommandBatchDecodesUpsertDynamicReticlesCommandWithSeveralReticles)
{
    mfd::transport::CommandEnvelope envelope;
    auto* upsert = envelope.add_commands()->mutable_upsert_dynamic_reticles();
    upsert->set_page_id(11U);
    upsert->set_template_transport_id(55U);

    auto* first = upsert->add_reticles();
    first->set_runtime_reticle_id(1U);
    first->mutable_patch()->mutable_position()->set_x(0.1f);
    first->mutable_patch()->mutable_position()->set_y(0.2f);

    auto* second = upsert->add_reticles();
    second->set_runtime_reticle_id(2U);
    second->mutable_patch()->set_rotation_degrees(90.0f);

    auto* third = upsert->add_reticles();
    third->set_runtime_reticle_id(3U);

    const auto decoded = DeserializeEnvelope(envelope);

    ASSERT_TRUE(decoded.has_value());
    ASSERT_EQ(decoded->commands.size(), 1U);
    const auto* command = std::get_if<mfd::UpsertDynamicReticlesCommand>(&decoded->commands.front());
    ASSERT_NE(command, nullptr);
    EXPECT_EQ(command->pageId, 11U);
    EXPECT_EQ(command->templateTransportId, 55U);
    ASSERT_EQ(command->reticles.size(), 3U);
    EXPECT_EQ(command->reticles[0].runtimeReticleId, 1U);
    ASSERT_TRUE(command->reticles[0].patch.position.has_value());
    EXPECT_FLOAT_EQ(command->reticles[0].patch.position->x, 0.1f);
    EXPECT_FLOAT_EQ(command->reticles[0].patch.position->y, 0.2f);
    EXPECT_EQ(command->reticles[1].runtimeReticleId, 2U);
    ASSERT_TRUE(command->reticles[1].patch.rotationDegrees.has_value());
    EXPECT_FLOAT_EQ(*command->reticles[1].patch.rotationDegrees, 90.0f);
    EXPECT_EQ(command->reticles[2].runtimeReticleId, 3U);
    EXPECT_FALSE(command->reticles[2].patch.position.has_value());
}

TEST(CommandTypesTests, DeserializeCommandBatchDecodesSetDynamicReticleSetVisibilityCommand)
{
    mfd::transport::CommandEnvelope envelope;
    auto* visibility = envelope.add_commands()->mutable_set_dynamic_reticle_set_visibility();
    visibility->set_page_id(11U);
    visibility->set_template_transport_id(55U);
    visibility->set_visible(false);

    const auto decoded = DeserializeEnvelope(envelope);

    ASSERT_TRUE(decoded.has_value());
    ASSERT_EQ(decoded->commands.size(), 1U);
    const auto* command = std::get_if<mfd::SetDynamicReticleSetVisibilityCommand>(&decoded->commands.front());
    ASSERT_NE(command, nullptr);
    EXPECT_EQ(command->pageId, 11U);
    EXPECT_EQ(command->templateTransportId, 55U);
    EXPECT_FALSE(command->visible);
}

TEST(CommandTypesTests, DeserializeCommandBatchDecodesSetDynamicReticleSetStrobeMagnetEnabledCommand)
{
    mfd::transport::CommandEnvelope envelope;
    auto* magnet = envelope.add_commands()->mutable_set_dynamic_reticle_set_strobe_magnet_enabled();
    magnet->set_page_id(11U);
    magnet->set_template_transport_id(55U);
    magnet->set_enabled(true);

    const auto decoded = DeserializeEnvelope(envelope);

    ASSERT_TRUE(decoded.has_value());
    ASSERT_EQ(decoded->commands.size(), 1U);
    const auto* command =
        std::get_if<mfd::SetDynamicReticleSetStrobeMagnetEnabledCommand>(&decoded->commands.front());
    ASSERT_NE(command, nullptr);
    EXPECT_EQ(command->pageId, 11U);
    EXPECT_EQ(command->templateTransportId, 55U);
    EXPECT_TRUE(command->enabled);
}

TEST(CommandTypesTests, DeserializeCommandBatchDecodesRemoveDynamicReticleCommand)
{
    mfd::transport::CommandEnvelope envelope;
    auto* target = envelope.add_commands()->mutable_remove_dynamic_reticle()->mutable_target();
    target->set_page_id(11U);
    target->set_runtime_reticle_id(99U);

    const auto decoded = DeserializeEnvelope(envelope);

    ASSERT_TRUE(decoded.has_value());
    ASSERT_EQ(decoded->commands.size(), 1U);
    const auto* command = std::get_if<mfd::RemoveDynamicReticleCommand>(&decoded->commands.front());
    ASSERT_NE(command, nullptr);
    EXPECT_EQ(command->target.pageId, 11U);
    EXPECT_EQ(command->target.runtimeReticleId, 99U);
}

TEST(CommandTypesTests, DeserializeCommandBatchDecodesResetWindowCommand)
{
    mfd::transport::CommandEnvelope envelope;
    envelope.add_commands()->mutable_reset_window();

    const auto decoded = DeserializeEnvelope(envelope);

    ASSERT_TRUE(decoded.has_value());
    ASSERT_EQ(decoded->commands.size(), 1U);
    EXPECT_NE(std::get_if<mfd::ResetWindowCommand>(&decoded->commands.front()), nullptr);
}

TEST(CommandTypesTests, DeserializeCommandBatchDecodesReticlePatchTextsById)
{
    mfd::transport::CommandEnvelope envelope;
    auto* update = envelope.add_commands()->mutable_update_reticle();
    update->mutable_target()->set_page_id(11U);
    update->mutable_target()->set_reticle_id(22U);
    (*update->mutable_patch()->mutable_texts_by_id())[55U] = "HDG";
    (*update->mutable_patch()->mutable_texts_by_id())[56U] = "ALT";

    const auto decoded = DeserializeEnvelope(envelope);

    ASSERT_TRUE(decoded.has_value());
    const auto* command = std::get_if<mfd::UpdateReticleCommand>(&decoded->commands.front());
    ASSERT_NE(command, nullptr);
    ASSERT_EQ(command->patch.textsById.size(), 2U);
    EXPECT_EQ(command->patch.textsById.at(55U), "HDG");
    EXPECT_EQ(command->patch.textsById.at(56U), "ALT");
}

TEST(CommandTypesTests, DeserializeCommandBatchDecodesReticlePatchLetterSpacingsById)
{
    mfd::transport::CommandEnvelope envelope;
    auto* update = envelope.add_commands()->mutable_update_reticle();
    update->mutable_target()->set_page_id(11U);
    update->mutable_target()->set_reticle_id(22U);
    (*update->mutable_patch()->mutable_letter_spacings_by_id())[55U] = 0.02f;
    (*update->mutable_patch()->mutable_letter_spacings_by_id())[56U] = -0.01f;

    const auto decoded = DeserializeEnvelope(envelope);

    ASSERT_TRUE(decoded.has_value());
    const auto* command = std::get_if<mfd::UpdateReticleCommand>(&decoded->commands.front());
    ASSERT_NE(command, nullptr);
    ASSERT_EQ(command->patch.letterSpacingsById.size(), 2U);
    EXPECT_FLOAT_EQ(command->patch.letterSpacingsById.at(55U), 0.02f);
    EXPECT_FLOAT_EQ(command->patch.letterSpacingsById.at(56U), -0.01f);
}

TEST(CommandTypesTests, DeserializeCommandBatchDecodesReticlePatchPrimitivePatchesById)
{
    mfd::transport::CommandEnvelope envelope;
    auto* update = envelope.add_commands()->mutable_update_reticle();
    update->mutable_target()->set_page_id(11U);
    update->mutable_target()->set_reticle_id(22U);
    auto* firstPrimitive = &(*update->mutable_patch()->mutable_primitive_patches_by_id())[33U];
    firstPrimitive->set_visible(true);
    firstPrimitive->set_radius(0.4f);
    auto* secondPrimitive = &(*update->mutable_patch()->mutable_primitive_patches_by_id())[34U];
    secondPrimitive->set_text("123");
    secondPrimitive->set_letter_spacing(0.05f);

    const auto decoded = DeserializeEnvelope(envelope);

    ASSERT_TRUE(decoded.has_value());
    const auto* command = std::get_if<mfd::UpdateReticleCommand>(&decoded->commands.front());
    ASSERT_NE(command, nullptr);
    ASSERT_EQ(command->patch.primitivePatchesById.size(), 2U);
    const mfd::PrimitivePatch& first = command->patch.primitivePatchesById.at(33U);
    ASSERT_TRUE(first.visible.has_value());
    EXPECT_TRUE(*first.visible);
    ASSERT_TRUE(first.radius.has_value());
    EXPECT_FLOAT_EQ(*first.radius, 0.4f);
    const mfd::PrimitivePatch& second = command->patch.primitivePatchesById.at(34U);
    ASSERT_TRUE(second.text.has_value());
    EXPECT_EQ(*second.text, "123");
    ASSERT_TRUE(second.letterSpacing.has_value());
    EXPECT_FLOAT_EQ(*second.letterSpacing, 0.05f);
}

TEST(CommandTypesTests, DeserializeCommandBatchDecodesPrimitivePatchPoints)
{
    mfd::transport::CommandEnvelope envelope;
    auto* update = envelope.add_commands()->mutable_update_reticle();
    update->mutable_target()->set_page_id(11U);
    update->mutable_target()->set_reticle_id(22U);
    auto* primitivePatch = &(*update->mutable_patch()->mutable_primitive_patches_by_id())[33U];
    auto* firstPoint = primitivePatch->add_points();
    firstPoint->set_x(-0.2f);
    firstPoint->set_y(0.1f);
    auto* secondPoint = primitivePatch->add_points();
    secondPoint->set_x(0.0f);
    secondPoint->set_y(0.25f);
    auto* thirdPoint = primitivePatch->add_points();
    thirdPoint->set_x(0.3f);
    thirdPoint->set_y(-0.1f);

    const auto decoded = DeserializeEnvelope(envelope);

    ASSERT_TRUE(decoded.has_value());
    const auto* command = std::get_if<mfd::UpdateReticleCommand>(&decoded->commands.front());
    ASSERT_NE(command, nullptr);
    const mfd::PrimitivePatch& primitive = command->patch.primitivePatchesById.at(33U);
    ASSERT_TRUE(primitive.points.has_value());
    ASSERT_EQ(primitive.points->size(), 3U);
    EXPECT_FLOAT_EQ(primitive.points->at(0).x, -0.2f);
    EXPECT_FLOAT_EQ(primitive.points->at(0).y, 0.1f);
    EXPECT_FLOAT_EQ(primitive.points->at(1).x, 0.0f);
    EXPECT_FLOAT_EQ(primitive.points->at(1).y, 0.25f);
    EXPECT_FLOAT_EQ(primitive.points->at(2).x, 0.3f);
    EXPECT_FLOAT_EQ(primitive.points->at(2).y, -0.1f);
}

TEST(CommandTypesTests, DeserializeCommandBatchRejectsMalformedProtobufPayload)
{
    std::string error;
    const std::string malformed = "\xFF\xFF\xFF\xFF not a protobuf payload";

    const auto decoded = mfd::DeserializeCommandBatch(malformed, &error);

    EXPECT_FALSE(decoded.has_value());
    EXPECT_EQ(error, "Unable to parse Protocol Buffers command payload");
}

TEST(CommandTypesTests, DeserializeCommandBatchRejectsEnvelopeWithoutCommands)
{
    mfd::transport::CommandEnvelope envelope;
    envelope.set_sequence(9U);

    std::string error;
    const auto decoded = DeserializeEnvelope(envelope, &error);

    EXPECT_FALSE(decoded.has_value());
    EXPECT_EQ(error, "Protocol Buffers command payload is empty");
}

TEST(CommandTypesTests, DeserializeCommandBatchRejectsCommandWithoutPayload)
{
    mfd::transport::CommandEnvelope envelope;
    envelope.add_commands();

    std::string error;
    const auto decoded = DeserializeEnvelope(envelope, &error);

    EXPECT_FALSE(decoded.has_value());
    EXPECT_EQ(error, "Protocol Buffers command payload is empty");
}

TEST(CommandTypesTests, DeserializeCommandBatchRejectsInvalidCommandInsideBatch)
{
    mfd::transport::CommandEnvelope envelope;
    envelope.add_commands()->mutable_activate_page()->set_page_id(11U);
    envelope.add_commands()->mutable_activate_page()->set_page_id(0U);

    std::string error;
    const auto decoded = DeserializeEnvelope(envelope, &error);

    EXPECT_FALSE(decoded.has_value());
    EXPECT_EQ(error, "ActivatePageCommand requires a pageId or page name");
}


TEST(CommandTypesTests, ExactWireContributionsMatchEncodingAtVarintBoundaries)
{
    for (const std::size_t textSize : {0U, 1U, 127U, 128U, 255U, 16383U, 16384U})
    {
        mfd::CommandBatch batch;
        batch.sequence = 16384U;
        batch.mappingHash = std::string(128U, 'h');
        batch.fragment = mfd::CommandBatchFragment {
            std::numeric_limits<std::uint64_t>::max(), 128U, 16384U, 127U, 128U};
        mfd::UpdateReticleCommand update;
        update.target.pageId = 128U;
        update.target.reticleId = 16384U;
        // Several bounded strings exercise a >16K nested protobuf length without
        // exceeding the existing per-string safety budget.
        for (std::size_t index = 0U; index < textSize / 1024U + 1U; ++index)
        {
            update.patch.textsById.emplace(index + 1U, std::string(std::min(textSize, std::size_t {1024U}), 'v'));
        }
        batch.commands.emplace_back(std::move(update));
        batch.commands.emplace_back(mfd::ResetWindowCommand {});
        const auto view = mfd::detail::ViewBatch(batch);
        std::size_t predicted = mfd::detail::EnvelopeMetadataWireSize(view);
        for (const auto& command : batch.commands) predicted += mfd::detail::CommandFieldWireSize(command);
        const std::string payload = mfd::SerializeCommandBatch(batch);
        EXPECT_EQ(predicted, payload.size());
        EXPECT_EQ(mfd::detail::BatchWireSize(view), payload.size());
        EXPECT_EQ(mfd::detail::SerializeBatch(view, payload.size()).size(), payload.size());
        EXPECT_TRUE(mfd::detail::SerializeBatch(view, payload.size() - 1U).empty());
    }
}

TEST(CommandTypesTests, ArenaEncodingMatchesIndependentProtobufCompositeMessage)
{
    mfd::CommandBatch batch;
    batch.sequence = 42U;
    batch.mappingHash = "mapping";
    mfd::UpdateReticleCommand update;
    update.target.pageId = 11U;
    update.target.reticleId = 22U;
    update.patch.visible = false;
    update.patch.textsById.emplace(66U, "second");
    update.patch.textsById.emplace(33U, "first");
    update.patch.letterSpacingsById.emplace(33U, 0.25f);
    update.patch.primitivePatchesById[33U].text = "primitive";
    update.patch.primitivePatchesById[33U].position = mfd::Vec2 {1.0f, 2.0f};
    batch.commands.emplace_back(std::move(update));

    mfd::transport::CommandEnvelope expected;
    expected.set_sequence(42U);
    expected.set_mapping_hash("mapping");
    auto& command = *expected.add_commands()->mutable_update_reticle();
    command.mutable_target()->set_page_id(11U);
    command.mutable_target()->set_reticle_id(22U);
    auto& patch = *command.mutable_patch();
    patch.set_visible(false);
    (*patch.mutable_texts_by_id())[33U] = "first";
    (*patch.mutable_texts_by_id())[66U] = "second";
    (*patch.mutable_letter_spacings_by_id())[33U] = 0.25f;
    auto& primitive = (*patch.mutable_primitive_patches_by_id())[33U];
    primitive.set_text("primitive");
    primitive.mutable_position()->set_x(1.0f);
    primitive.mutable_position()->set_y(2.0f);
    mfd::transport::CommandEnvelope actual;
    ASSERT_TRUE(actual.ParseFromString(mfd::SerializeCommandBatch(batch)));
    // Protobuf semantic comparison deliberately does not depend on map iteration order.
    EXPECT_TRUE(google::protobuf::util::MessageDifferencer::Equals(expected, actual));
}

namespace
{
/** @brief Alternates large/small and failed encodings to detect retained or shared state. */
void VerifyIndependentEncoding(const std::uint32_t sequence)
{
    for (std::size_t iteration = 0; iteration < 64U; ++iteration)
    {
        mfd::CommandBatch batch;
        batch.sequence = sequence;
        batch.mappingHash = std::to_string(sequence);
        mfd::UpdateReticleCommand update;
        update.target.pageId = 11U;
        update.target.reticleId = 22U;
        update.patch.textsById.emplace(33U, std::string(512U, static_cast<char>('a' + sequence)));
        batch.commands.emplace_back(std::move(update));
        const std::string retained = mfd::SerializeCommandBatch(batch);
        std::get<mfd::UpdateReticleCommand>(batch.commands.front()).patch.thickness =
            std::numeric_limits<float>::infinity();
        EXPECT_THROW(mfd::SerializeCommandBatch(batch), std::runtime_error);
        batch.commands.clear();
        batch.commands.emplace_back(mfd::ResetWindowCommand {});
        const auto reset = mfd::DeserializeCommandBatch(mfd::SerializeCommandBatch(batch));
        ASSERT_TRUE(reset.has_value());
        ASSERT_EQ(reset->commands.size(), 1U);
        EXPECT_TRUE(std::holds_alternative<mfd::ResetWindowCommand>(reset->commands.front()));
        const auto decoded = mfd::DeserializeCommandBatch(retained);
        ASSERT_TRUE(decoded.has_value());
        EXPECT_EQ(decoded->sequence, sequence);
        EXPECT_EQ(decoded->mappingHash, std::to_string(sequence));
        EXPECT_EQ(std::get<mfd::UpdateReticleCommand>(decoded->commands.front()).patch.textsById.at(33U),
                  std::string(512U, static_cast<char>('a' + sequence)));
    }
}
}

TEST(CommandTypesTests, ConcurrentEncodersKeepReturnedBuffersIndependentAfterFailures)
{
    std::vector<std::future<void>> workers;
    for (std::uint32_t index = 0; index < 4U; ++index)
    {
        workers.emplace_back(std::async(std::launch::async, VerifyIndependentEncoding, index));
    }
    for (auto& worker : workers) worker.get();
}

TEST(ColorPresetTests, StableValuesAndExactPalette)
{
    constexpr mfd::ColorRgba expected[] = {
        {0, 0, 0, 255}, {255, 255, 255, 255}, {255, 96, 96, 255}, {0, 255, 102, 255},
        {0, 120, 255, 255}, {249, 214, 111, 255}, {77, 224, 255, 255}, {255, 203, 107, 255}};
    constexpr mfd::ColorPreset presets[] = {
        mfd::ColorPreset::Black, mfd::ColorPreset::White, mfd::ColorPreset::Red, mfd::ColorPreset::Green,
        mfd::ColorPreset::Blue, mfd::ColorPreset::Yellow, mfd::ColorPreset::Cyan, mfd::ColorPreset::Amber};
    static_assert(mfd::TryColorPreset(mfd::ColorPreset::Blue)->b == 255);
    EXPECT_EQ(static_cast<int>(mfd::ColorPreset::Custom), 0);
    for (int index = 0; index < 8; ++index)
    {
        EXPECT_EQ(static_cast<int>(presets[index]), index + 1);
        const auto color = mfd::TryColorPreset(presets[index]);
        ASSERT_TRUE(color);
        EXPECT_EQ(color->r, expected[index].r);
        EXPECT_EQ(color->g, expected[index].g);
        EXPECT_EQ(color->b, expected[index].b);
        EXPECT_EQ(color->a, expected[index].a);
    }
    EXPECT_FALSE(mfd::TryColorPreset(mfd::ColorPreset::Custom));
    EXPECT_FALSE(mfd::TryColorPreset(static_cast<mfd::ColorPreset>(-1)));
    EXPECT_FALSE(mfd::TryColorPreset(static_cast<mfd::ColorPreset>(256)));
}

TEST(ColorPresetTests, WirePresenceAndInvalidCombinationsForEveryColorProperty)
{
    // Include explicit zero, unknown negative/positive values, and absent enum/RGBA.
    for (const int preset : {-1, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 256})
    {
        for (const bool hasPreset : {false, true})
        {
            for (const bool hasRgba : {false, true})
            {
                for (int property = 0; property < 3; ++property)
                {
                    SCOPED_TRACE(::testing::Message() << preset << '/' << hasPreset << '/' << hasRgba << '/' << property);
                    mfd::transport::CommandEnvelope envelope;
                    auto* update = envelope.add_commands()->mutable_update_reticle();
                    update->mutable_target()->set_page_id(1);
                    update->mutable_target()->set_reticle_id(2);
                    auto* reticle = update->mutable_patch();
                    auto& primitive = (*reticle->mutable_primitive_patches_by_id())[3];
                    const auto wirePreset = static_cast<mfd::transport::ColorPreset>(preset);
                    if (property == 0)
                    {
                        if (hasPreset) reticle->set_color_preset(wirePreset);
                        if (hasRgba) reticle->set_packed_rgba(0xB4FFA050U);
                    }
                    else if (property == 1)
                    {
                        if (hasPreset) primitive.set_color_preset(wirePreset);
                        if (hasRgba) primitive.set_packed_rgba(0xB4FFA050U);
                    }
                    else
                    {
                        if (hasPreset) primitive.set_fill_color_preset(wirePreset);
                        if (hasRgba) primitive.set_fill_packed_rgba(0xB4FFA050U);
                    }
                    const bool valid = !hasPreset || (preset == 0 ? hasRgba : preset >= 1 && preset <= 8 && !hasRgba);
                    const auto decoded = DeserializeEnvelope(envelope);
                    ASSERT_EQ(decoded.has_value(), valid);
                    if (!valid) continue;
                    mfd::transport::CommandEnvelope roundTrip;
                    ASSERT_TRUE(roundTrip.ParseFromString(mfd::SerializeCommandBatch(*decoded)));
                    EXPECT_TRUE(google::protobuf::util::MessageDifferencer::Equals(envelope, roundTrip));
                    const auto& patch = std::get<mfd::UpdateReticleCommand>(decoded->commands.front()).patch;
                    const auto& rgba = property == 0 ? patch.color :
                                       property == 1 ? patch.primitivePatchesById.at(3).color :
                                                       patch.primitivePatchesById.at(3).fillColor;
                    if (hasRgba)
                    {
                        ASSERT_TRUE(rgba);
                        EXPECT_EQ(rgba->r, 80);
                        EXPECT_EQ(rgba->g, 160);
                        EXPECT_EQ(rgba->b, 255);
                        EXPECT_EQ(rgba->a, 180);
                    }
                }
            }
        }
    }
}

TEST(ColorPresetTests, InvalidClientPatchCannotSerialize)
{
    mfd::UpdateReticleCommand update;
    update.target.pageId = 1;
    update.target.reticleId = 2;
    update.patch.colorPreset = mfd::ColorPreset::Custom;
    mfd::CommandBatch batch;
    batch.commands.push_back(update);
    EXPECT_THROW(mfd::SerializeCommandBatch(batch), std::runtime_error);
    update.patch.colorPreset = mfd::ColorPreset::Blue;
    update.patch.color = mfd::ColorRgba {1, 2, 3, 4};
    batch.commands.front() = update;
    EXPECT_THROW(mfd::SerializeCommandBatch(batch), std::runtime_error);
}

TEST(CommandTypesTests, TextDecorationFlagsRoundTripIndependently)
{
    mfd::PrimitivePatch primitivePatch;
    primitivePatch.textDecoration.boxed = true;
    primitivePatch.textDecoration.underlined = false;

    mfd::ReticlePatch patch;
    patch.primitivePatchesById.emplace(55U, primitivePatch);

    mfd::CommandBatch batch;
    batch.sequence = 4U;
    batch.commands.push_back(mfd::UpdateReticleCommand {
        mfd::StaticReticleHandle {"Radar", "heading_box", 11U, 22U},
        patch});

    const auto decoded = mfd::DeserializeCommandBatch(mfd::SerializeCommandBatch(batch));

    ASSERT_TRUE(decoded.has_value());
    const auto* update = std::get_if<mfd::UpdateReticleCommand>(&decoded->commands.front());
    ASSERT_NE(update, nullptr);
    const mfd::TextDecorationPatch& decoration = update->patch.primitivePatchesById.at(55U).textDecoration;
    ASSERT_TRUE(decoration.boxed.has_value());
    EXPECT_TRUE(*decoration.boxed);
    ASSERT_TRUE(decoration.underlined.has_value());
    EXPECT_FALSE(*decoration.underlined);
    EXPECT_FALSE(decoration.crossed.has_value());
    EXPECT_FALSE(decoration.struckThrough.has_value());
}

TEST(CommandTypesTests, PatchWithoutTextDecorationKeepsEveryFlagAbsentOnTheWire)
{
    mfd::transport::CommandEnvelope envelope;
    auto* update = envelope.add_commands()->mutable_update_reticle();
    update->mutable_target()->set_page_id(11U);
    update->mutable_target()->set_reticle_id(22U);
    auto* primitive = &(*update->mutable_patch()->mutable_primitive_patches_by_id())[33U];
    primitive->set_text("123");

    const auto decoded = DeserializeEnvelope(envelope);

    ASSERT_TRUE(decoded.has_value());
    const auto* command = std::get_if<mfd::UpdateReticleCommand>(&decoded->commands.front());
    ASSERT_NE(command, nullptr);
    const mfd::TextDecorationPatch& decoration = command->patch.primitivePatchesById.at(33U).textDecoration;
    EXPECT_FALSE(decoration.boxed.has_value());
    EXPECT_FALSE(decoration.crossed.has_value());
    EXPECT_FALSE(decoration.underlined.has_value());
    EXPECT_FALSE(decoration.struckThrough.has_value());

    primitive->set_text_crossed(true);
    primitive->set_text_struck_through(true);
    const auto decorated = DeserializeEnvelope(envelope);
    ASSERT_TRUE(decorated.has_value());
    const auto* decoratedCommand = std::get_if<mfd::UpdateReticleCommand>(&decorated->commands.front());
    ASSERT_NE(decoratedCommand, nullptr);
    const mfd::TextDecorationPatch& flags = decoratedCommand->patch.primitivePatchesById.at(33U).textDecoration;
    EXPECT_EQ(flags.crossed, true);
    EXPECT_EQ(flags.struckThrough, true);
    EXPECT_FALSE(flags.boxed.has_value());
}
