#!/usr/bin/env python3
"""Integration tests for the client API UI generator."""

from __future__ import annotations

import argparse
import importlib.util
import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

GENERATOR_PATH: Path | None = None


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser()
    parser.add_argument("--generator", required=True)
    return parser.parse_known_args()[0]


class GenerateUiTests(unittest.TestCase):
    def setUp(self) -> None:
        assert GENERATOR_PATH is not None
        self.generator = GENERATOR_PATH
        self.assertTrue(self.generator.exists(), f"Generator script not found: {self.generator}")

    def test_container_child_identity_matches_runtime(self) -> None:
        import importlib.util
        module_path = Path(__file__).resolve().parents[2] / "extensions/apilevel1/generator/generate_containers.py"
        spec = importlib.util.spec_from_file_location("container_identity_test", module_path)
        module = importlib.util.module_from_spec(spec)
        sys.modules[spec.name] = module
        spec.loader.exec_module(module)
        for reference in ("child", " Child", "Child ", "unknown"):
            with self.subTest(reference=reference), self.assertRaisesRegex(RuntimeError, "unknown child"):
                module.collect_container_specs("Main", {"containers": [
                    {"id": "Parent", "children": [{"id": reference}]}, {"id": "Child"}]}, set())
        for duplicate in ("child", " Child "):
            with self.subTest(duplicate=duplicate), self.assertRaisesRegex(RuntimeError, "duplicate"):
                module.collect_container_specs("Main", {"containers": [{"id": "Child"}, {"id": duplicate}]}, set())
        specs = module.collect_container_specs("Main", {"containers": [
            {"id": "Parent", "children": [{"id": "Child"}]}, {"id": "Child", "exposed": True}]}, set())
        self.assertEqual(specs[0].canonical_key, "page/main/container/child")
        self.assertEqual(specs[0].container_id, "Child")

    def test_api_level_zero_is_byte_identical_to_an_omitted_level(self) -> None:
        with tempfile.TemporaryDirectory() as temp_dir:
            root = Path(temp_dir)
            page = root / "page.json"
            window = root / "window.json"
            (root / "reticles").mkdir()
            page.write_text(
                json.dumps(
                    {
                        "name": "Main",
                        "layers": [{"id": "default"}],
                        "staticReticles": [
                            {
                                "id": "marker",
                                "layerId": "default",
                                "elements": [{"id": "label", "type": "text", "exposed": True}],
                            }
                        ],
                    }
                ),
                encoding="utf-8",
            )

            legacy_window = {
                "title": "Legacy",
                "reticleLibraryFolder": "reticles",
                "pages": [page.name],
            }
            window.write_text(json.dumps(legacy_window), encoding="utf-8")
            outputs = [root / "GeneratedUi.h", root / "GeneratedUi.cpp", root / "GeneratedUi.generated.map"]
            command = [
                sys.executable,
                str(self.generator),
                "--window-json",
                str(window),
                "--output-header",
                str(outputs[0]),
                "--output-source",
                str(outputs[1]),
                "--output-map",
                str(outputs[2]),
                "--namespace",
                "generated_ui",
                "--header-include",
                "GeneratedUi.h",
                "--force-overwrite",
            ]

            subprocess.run(command, check=True)
            implicit_outputs = [output.read_bytes() for output in outputs]
            implicit_map = json.loads(implicit_outputs[2].decode("utf-8"))

            explicit_window = dict(legacy_window)
            explicit_window["apiLevel"] = 0
            window.write_text(json.dumps(explicit_window), encoding="utf-8")
            subprocess.run(command, check=True)
            explicit_outputs = [output.read_bytes() for output in outputs]
            explicit_map = json.loads(explicit_outputs[2].decode("utf-8"))

            self.assertEqual(explicit_outputs, implicit_outputs)
            self.assertEqual(explicit_map["mappingHash"], implicit_map["mappingHash"])
            self.assertEqual(explicit_map["pages"], implicit_map["pages"])
            self.assertEqual(explicit_map["reticles"], implicit_map["reticles"])
            self.assertEqual(explicit_map["primitives"], implicit_map["primitives"])
            self.assertNotIn("apiLevel", explicit_map)

    def test_control_characters_stay_inside_one_cpp_literal(self) -> None:
        spec = importlib.util.spec_from_file_location("generate_ui", self.generator)
        assert spec is not None and spec.loader is not None
        generate_ui = importlib.util.module_from_spec(spec)
        sys.modules[spec.name] = generate_ui
        self.addCleanup(sys.modules.pop, spec.name, None)
        spec.loader.exec_module(generate_ui)

        self.assertEqual(generate_ui.cpp_string("A\nB\t7"), "A\\012B\\0117")
        self.assertEqual(generate_ui.cpp_string("\"\\"), "\\\"\\\\")

    def test_empty_page_class_suffix_derives_the_ui_name_on_python_37(self) -> None:
        with tempfile.TemporaryDirectory() as temp_dir:
            root = Path(temp_dir)
            page = root / "status.json"
            window = root / "window.json"
            output_header = root / "GeneratedUi.h"
            page.write_text(
                json.dumps(
                    {
                        "name": "Status Page",
                        "layers": [{"id": "default"}],
                        "staticReticles": [],
                    }
                ),
                encoding="utf-8",
            )
            window.write_text(json.dumps({"pages": [page.name]}), encoding="utf-8")

            subprocess.run(
                [
                    sys.executable,
                    str(self.generator),
                    "--window-json",
                    str(window),
                    "--output-header",
                    str(output_header),
                    "--output-source",
                    str(root / "GeneratedUi.cpp"),
                    "--output-map",
                    str(root / "GeneratedUi.generated.map"),
                    "--page-class-suffix",
                    "",
                    "--force-overwrite",
                ],
                check=True,
            )

            self.assertIn("class StatusMockupUi", output_header.read_text(encoding="utf-8"))

    def test_rejects_unsupported_and_malformed_api_levels(self) -> None:
        with tempfile.TemporaryDirectory() as temp_dir:
            root = Path(temp_dir)
            page = root / "page.json"
            window = root / "window.json"
            page.write_text(
                json.dumps({"name": "Main", "layers": [{"id": "default"}], "staticReticles": []}),
                encoding="utf-8",
            )
            command = [
                sys.executable,
                str(self.generator),
                "--window-json",
                str(window),
                "--output-header",
                str(root / "GeneratedUi.h"),
                "--output-source",
                str(root / "GeneratedUi.cpp"),
                "--output-map",
                str(root / "GeneratedUi.generated.map"),
                "--force-overwrite",
            ]

            for api_level in (2, -1, 0.5, "0", True, None):
                window.write_text(
                    json.dumps({"apiLevel": api_level, "pages": [page.name]}),
                    encoding="utf-8",
                )
                result = subprocess.run(command, capture_output=True, text=True, check=False)
                self.assertNotEqual(result.returncode, 0, api_level)
                self.assertIn("apiLevel", result.stderr)

    def test_level_one_generates_exposed_container_api_and_map(self) -> None:
        with tempfile.TemporaryDirectory() as temp_dir:
            root = Path(temp_dir)
            page = root / "page.json"
            window = root / "window.json"
            page.write_text(
                json.dumps(
                    {
                        "name": "Main",
                        "layers": [{"id": "default"}],
                        "staticReticles": [],
                        "containers": [
                            {
                                "id": "main_panel",
                                "type": "linear",
                                "exposed": True,
                                "visible": True,
                                "enabled": False,
                                "scrolling": {"offset": [0.0, 0.25]},
                                "children": [{"id": "details"}],
                            },
                            {"id": "details", "type": "grid", "exposed": False},
                        ],
                    }
                ),
                encoding="utf-8",
            )
            window.write_text(
                json.dumps({"apiLevel": 1, "pages": [page.name]}),
                encoding="utf-8",
            )
            header = root / "GeneratedUi.h"
            source = root / "GeneratedUi.cpp"
            generated_map = root / "GeneratedUi.generated.map"
            subprocess.run(
                [
                    sys.executable,
                    str(self.generator),
                    "--window-json",
                    str(window),
                    "--output-header",
                    str(header),
                    "--output-source",
                    str(source),
                    "--output-map",
                    str(generated_map),
                    "--force-overwrite",
                ],
                check=True,
            )

            header_text = header.read_text(encoding="utf-8")
            source_text = source.read_text(encoding="utf-8")
            mapping = json.loads(generated_map.read_text(encoding="utf-8"))
            self.assertIn('#include "mfd/client/Container.h"', header_text)
            self.assertIn("mfd::client::Container& MainPanel() noexcept;", header_text)
            self.assertIn('"main_panel"', source_text)
            self.assertEqual(len(mapping["containers"]), 1)
            self.assertEqual(mapping["containers"][0]["containerId"], "main_panel")
            inputs = subprocess.run(
                [sys.executable, str(self.generator), "--window-json", str(window),
                 "--output-header", str(header), "--output-source", str(source),
                 "--output-map", str(generated_map), "--print-inputs"],
                capture_output=True, text=True, check=True,
            )
            extension = self.generator.resolve().parents[3] / "extensions/apilevel1/generator/generate_containers.py"
            self.assertIn(extension.as_posix(), inputs.stdout.splitlines())

    def test_level_one_without_exposed_containers_keeps_legacy_generated_contract(self) -> None:
        with tempfile.TemporaryDirectory() as temp_dir:
            root = Path(temp_dir)
            page = root / "page.json"
            window = root / "window.json"
            page.write_text(
                json.dumps(
                    {
                        "name": "Main",
                        "layers": [{"id": "default"}],
                        "staticReticles": [],
                        "containers": [{"id": "layout_only", "type": "canvas"}],
                    }
                ),
                encoding="utf-8",
            )
            window.write_text(json.dumps({"apiLevel": 1, "pages": [page.name]}), encoding="utf-8")
            header = root / "GeneratedUi.h"
            generated_map = root / "GeneratedUi.generated.map"
            subprocess.run(
                [
                    sys.executable,
                    str(self.generator),
                    "--window-json",
                    str(window),
                    "--output-header",
                    str(header),
                    "--output-source",
                    str(root / "GeneratedUi.cpp"),
                    "--output-map",
                    str(generated_map),
                    "--force-overwrite",
                ],
                check=True,
            )

            self.assertNotIn('mfd/client/Container.h', header.read_text(encoding="utf-8"))
            self.assertNotIn("containers", json.loads(generated_map.read_text(encoding="utf-8")))

    def test_rejects_malformed_container_catalogs_and_excessive_depth(self) -> None:
        with tempfile.TemporaryDirectory() as temp_dir:
            root = Path(temp_dir)
            page = root / "page.json"
            window = root / "window.json"
            window.write_text(json.dumps({"apiLevel": 1, "pages": [page.name]}), encoding="utf-8")
            command = [
                sys.executable, str(self.generator), "--window-json", str(window),
                "--output-header", str(root / "GeneratedUi.h"),
                "--output-source", str(root / "GeneratedUi.cpp"),
                "--output-map", str(root / "GeneratedUi.generated.map"), "--force-overwrite",
            ]
            deep = [
                {"id": f"node{index}", "children": [{"id": f"node{index + 1}"}]}
                for index in range(64)
            ] + [{"id": "node64"}]
            cases = [
                (None, "JSON array"), ({}, "JSON array"),
                ([{"id": "  "}], "non-empty id"),
                ([{"id": f"node{index}"} for index in range(4097)], "4096"),
                (deep, "64 levels"),
            ]
            for containers, diagnostic in cases:
                with self.subTest(diagnostic=diagnostic):
                    page.write_text(json.dumps({
                        "name": "Main", "layers": [{"id": "default"}], "containers": containers,
                    }), encoding="utf-8")
                    result = subprocess.run(command, capture_output=True, text=True, check=False)
                    self.assertNotEqual(result.returncode, 0)
                    self.assertIn(diagnostic, result.stderr)

    def test_generates_header_and_source_covering_full_ui_api(self) -> None:
        with tempfile.TemporaryDirectory() as temp_dir:
            root = Path(temp_dir)
            page_one = root / "radar_page.json"
            page_two = root / "status_page.json"
            template_dir = root / "reticles"
            template_dir.mkdir()

            (template_dir / "status_template.json").write_text(
                json.dumps(
                    {
                        "id": "status_template",
                        "elements": [
                            {"id": "status_value", "type": "text"},
                            {"id": "decor", "type": "line"},
                            {"id": "camera", "type": "externalStream", "streamId": "camera_dynamic", "exposed": True},
                        ],
                    }
                ),
                encoding="utf-8",
            )
            (template_dir / "cursor_template.json").write_text(
                json.dumps(
                    {
                        "id": "cursor_template",
                        "elements": [
                            {"id": "cursor_line", "type": "line", "exposed": True},
                            {"id": "camera", "type": "externalStream", "streamId": "camera_cursor", "exposed": True},
                        ],
                    }
                ),
                encoding="utf-8",
            )

            page_one.write_text(
                json.dumps(
                    {
                        "page": {
                            "name": "Radar",
                            "layers": [{"id": "default"}],
                            "activeStrobe": "Default",
                            "dynamicReticleBindings": [
                                {"templateId": "status_template", "layerId": "default", "orderInLayer": 0}
                            ],
                            "blinkTypes": [{"name": "attention"}],
                            "strobes": [
                                {
                                    "name": "Default",
                                    "id": "radar_strobe_default",
                                    "template": "cursor_template",
                                    "capture": {"shape": "rectangle", "radius": 0.12, "size": [0.30, 0.20]},
                                    "magnet": {"enabled": True, "radius": 0.18, "strength": 0.65},
                                },
                                {
                                    "name": "Strobe1",
                                    "id": "radar_strobe_1",
                                    "elements": [
                                        {"id": "marker_label", "type": "text", "text": "ALT", "exposed": True},
                                    ],
                                    "capture": {"shape": "circle", "radius": 0.09, "size": [0.18, 0.18]},
                                    "magnet": {"enabled": False, "radius": 0.10, "strength": 1.0},
                                },
                            ],
                            "staticReticles": [
                                {
                                    "id": "radar_status",
                                    "template": "status_template",
                                    "layerId": "default",
                                },
                                {
                                    "id": "track_box",
                                    "layerId": "default",
                                    "elements": [{"id": "shape", "type": "line"}],
                                },
                            ],
                        }
                    }
                ),
                encoding="utf-8",
            )

            page_two.write_text(
                json.dumps(
                    {
                        "name": "System",
                        "layers": [{"id": "default"}],
                        "staticReticles": [
                            {
                                "id": "systemStatus",
                                "layerId": "default",
                                "elements": [{"id": "systemStatus_value", "type": "text"}],
                            }
                        ],
                    }
                ),
                encoding="utf-8",
            )

            window = root / "window.json"
            window.write_text(
                json.dumps(
                    {
                        "title": "Cockpit",
                        "defaultPage": "system",
                        "reticleLibraryFolder": "reticles",
                        "pages": [
                            {"file": page_one.name},
                            page_two.name,
                        ],
                    }
                ),
                encoding="utf-8",
            )

            output_header = root / "GeneratedUi.h"
            output_source = root / "GeneratedUi.cpp"
            output_map = root / "GeneratedUi.generated.map"

            subprocess.run(
                [
                    sys.executable,
                    str(self.generator),
                    "--window-json",
                    str(window),
                    "--output-header",
                    str(output_header),
                    "--output-source",
                    str(output_source),
                    "--output-map",
                    str(output_map),
                    "--namespace",
                    "generated_ui",
                    "--header-include",
                    "GeneratedUi.h",
                ],
                check=True,
            )

            header_content = output_header.read_text(encoding="utf-8")
            source_content = output_source.read_text(encoding="utf-8")
            map_content = json.loads(output_map.read_text(encoding="utf-8"))
            self.assertIn("ExternalStreamHandle& Camera() noexcept;", header_content)
            self.assertIn("reticle->Camera().BindFeedback(streamFeedback_);", source_content)
            self.assertIn(".Camera().BindFeedback(feedbackState);", source_content)
            self.assertIn('"camera_dynamic"', source_content)

            for expected in [
                "AUTO-GENERATED FILE.",
                '#include "mfd/client/GeneratedUiSupport.h"',
                "class RadarMockupPage",
                "class SystemMockupPage",
                "class CockpitMockupUi",
                "class StatusTemplateDynamicReticle final : private mfd::client::DynamicReticle",
                "using mfd::client::DynamicReticle::ClearDirty;",
                "using mfd::client::DynamicReticle::IsAlive;",
                "using mfd::client::DynamicReticle::SetPosition;",
                "class StatusTemplateDynamicReticleSet final : private mfd::client::GeneratedDynamicReticleSet",
                "using mfd::client::GeneratedDynamicReticleSet::AppendCommands;",
                "using mfd::client::GeneratedDynamicReticleSet::ResetToAuthored;",
                "using mfd::client::GeneratedDynamicReticleSet::SetStrobeMagnetEnabled;",
                "using LineStyle = mfd::client::LineStyle;",
                "class RadarRadarStatusReticle final : private mfd::client::Reticle",
                "using mfd::client::Reticle::AppendCommands;",
                "using mfd::client::Reticle::ClearDirty;",
                "using mfd::client::Reticle::ResetToAuthored;",
                "using mfd::client::Reticle::SetScale;",
                "class RadarTrackBoxReticle final : private mfd::client::Reticle",
                "class RadarDefaultStrobeReticle final : private mfd::client::Reticle",
                "class RadarStrobe1StrobeReticle final : private mfd::client::Reticle",
                "class SystemSystemStatusReticle final : private mfd::client::Reticle",
                "void SetValue(std::string value);",
                "using MfdGeneratedPageTag = mfd::CommandClient::GeneratedPageTag;",
                "using RuntimeFeedbackState = mfd::client::RuntimeFeedbackState;",
                "static constexpr mfd::TransportId GeneratedId() noexcept",
                "static constexpr std::string_view MappingHash() noexcept",
                "bool SendStartup(mfd::CommandClient& client, const mfd::PageViewState& view, std::string statusText);",
                "bool ApplyFeedback(const mfd::StrobeStatusFeedback& feedback);",
                "bool ApplyFeedback(const mfd::ActivePageFeedback& feedback);",
                "bool ApplyFeedbackPayload(std::string_view payload, std::string* error = nullptr);",
                "std::size_t PollFeedback(mfd::IExchangeChannel& channel, std::size_t maxMessages = 64, std::string* error = nullptr);",
                "std::uint64_t TotalDecodedFeedbackPackets() const noexcept;",
                "bool WindowReportedClosing() const noexcept;",
                "void Run() noexcept;",
                "void Initialize() noexcept;",
                "std::vector<mfd::UserCommand> BuildBatch();",
                "std::vector<mfd::UserCommand> BuildResetBatch();",
                "mfd::CommandBatch BuildCommandBatch(std::uint32_t sequence = 0);",
                "mfd::CommandBatch BuildResetCommandBatch(std::uint32_t sequence = 0);",
                "bool SubmitLatest(mfd::client::LatestBatchPublisher& publisher, std::uint32_t sequence = 0);",
                "bool SubmitReset(mfd::client::LatestBatchPublisher& publisher, std::uint32_t sequence = 0);",
                "std::vector<mfd::UserCommand> BuildShutdownBatch(std::string statusText);",
                "mfd::CommandBatch BuildShutdownCommandBatch(std::uint32_t sequence, std::string statusText);",
                "bool SubmitShutdown(mfd::client::LatestBatchPublisher& publisher, std::uint32_t sequence, std::string statusText);",
                "WindowDisplay& Window() noexcept;",
                "RadarMockupPage& Radar() noexcept;",
                "SystemMockupPage& System() noexcept;",
                "explicit RadarMockupPage(RuntimeFeedbackState* feedbackState = nullptr);",
                "bool IsActive() const noexcept;",
                "BlinkType attention {\"attention\",",
                "using StrobeType = mfd::client::StrobeType;",
                "StatusTemplateDynamicReticleSet& DynamicStatusTemplate() noexcept;",
                "TextHandle& StatusValue() noexcept;",
                "LineHandle& Shape() noexcept;",
                "LineHandle& CursorLine() noexcept;",
                "TextHandle& MarkerLabel() noexcept;",
                "TextHandle& SystemStatusValue() noexcept;",
                "StrobeType defaultStrobe = StrobeType {\"Default\",",
                "StrobeType strobe1 = StrobeType {\"Strobe1\",",
                "StrobeHandle strobe;",
                "RadarDefaultStrobeReticle defaultReticle;",
                "RadarStrobe1StrobeReticle strobe1Reticle;",
                "RadarRadarStatusReticle radarStatus;",
                "RadarTrackBoxReticle trackBox;",
                "SystemSystemStatusReticle systemStatus;",
            ]:
                self.assertIn(expected, header_content)

            self.assertNotIn('#include "mfd/control/CommandClient.h"', header_content)
            self.assertNotIn('#include "mfd/client/Animation.h"', header_content)
            self.assertNotIn('#include "mfd/client/LatestBatchPublisher.h"', header_content)
            self.assertNotIn("DynamicReticleSet& Dynamic(std::string_view templateId);", header_content)
            self.assertNotIn("using Reticle = mfd::client::Reticle;", header_content)
            self.assertNotIn("using DynamicReticle = mfd::client::DynamicReticle;", header_content)
            self.assertNotIn("using GeneratedDynamicReticleSet = mfd::client::GeneratedDynamicReticleSet;", header_content)

            for expected in [
                "StatusTemplateDynamicReticle::StatusTemplateDynamicReticle(std::string_view reticleId)",
                "StatusTemplateDynamicReticleSet::StatusTemplateDynamicReticleSet(std::string_view pageName, const mfd::TransportId pageTransportId, RuntimeFeedbackState* feedbackState)",
                "mfd::client::GeneratedDynamicReticleSet(pageName, \"status_template\", pageTransportId, ",
                "StatusTemplateDynamicReticleSet& RadarMockupPage::DynamicStatusTemplate() noexcept",
                "RadarMockupPage::RadarMockupPage(RuntimeFeedbackState* feedbackState) :",
                "feedbackState_(feedbackState)",
                "strobe(Name(), {defaultStrobe, strobe1}, ",
                "bool RadarMockupPage::IsActive() const noexcept",
                "return feedbackState_ != nullptr && feedbackState_->IsPageActive(GeneratedId());",
                "void RadarMockupPage::Run() noexcept",
                "strobe.ClearDirty();",
                "strobe.ResetToAuthored();",
                "CockpitMockupUi::CockpitMockupUi() :",
                "radar_(&feedbackState_)",
                "window_.ClearDirty();",
                "window_.ResetToAuthored();",
                "SystemMockupPage::SetStatusCaption(std::string value)",
                "RadarRadarStatusReticle::SetValue(std::string value)",
                "systemStatus.SystemStatusValue().SetText(std::move(value));",
                "mfd::client::GeneratedDynamicReticleSet::Create()",
                "mfd::client::GeneratedDynamicReticleSet::Remove(reticle);",
                "if (!client.ActivatePage(system_))",
                "if (!client.SetPageView(system_, view.center, view.zoom))",
                "bool CockpitMockupUi::ApplyFeedback(const mfd::StrobeStatusFeedback& feedback)",
                "bool CockpitMockupUi::ApplyFeedback(const mfd::ActivePageFeedback& feedback)",
                "bool CockpitMockupUi::ApplyFeedbackPayload(std::string_view payload, std::string* error)",
                "std::size_t CockpitMockupUi::PollFeedback(mfd::IExchangeChannel& channel, const std::size_t maxMessages, std::string* error)",
                "std::uint64_t CockpitMockupUi::TotalDecodedFeedbackPackets() const noexcept",
                "bool CockpitMockupUi::WindowReportedClosing() const noexcept",
                "void CockpitMockupUi::Run() noexcept",
                "void CockpitMockupUi::Initialize() noexcept",
                "resetPending_ = true;",
                "commands.emplace_back(mfd::ResetWindowCommand {});",
                "std::vector<mfd::UserCommand> CockpitMockupUi::BuildResetBatch()",
                "mfd::CommandBatch CockpitMockupUi::BuildResetCommandBatch(const std::uint32_t sequence)",
                "batch.mappingHash = ",
                "const bool accepted = publisher.SubmitLatest([this, sequence]()",
                "stagedChangesPending_ = false;",
                "stagedChangesPending_ = stagedChangesPending_ || !accepted;",
                "if (stagedChangesPending_)",
                "return BuildCommandBatch(sequence);",
                "return BuildResetCommandBatch(sequence);",
                "const bool accepted = publisher.SubmitLatest([this, sequence, statusText = std::move(statusText)]() mutable",
                "return BuildShutdownCommandBatch(sequence, std::move(statusText));",
                "radar_.AppendShutdownCommands(commands, std::string {});",
                "system_.AppendShutdownCommands(commands, std::move(statusText));",
                "count += strobe.AppendCommands(commands) ? 1U : 0U;",
                "RadarDefaultStrobeReticle::RadarDefaultStrobeReticle() :",
                "RadarStrobe1StrobeReticle::RadarStrobe1StrobeReticle() :",
                "if (strobe.IsSelected(defaultStrobe))",
                "count += defaultReticle.AppendCommands(commands) ? 1U : 0U;",
                "if (strobe.IsSelected(strobe1))",
                "count += strobe1Reticle.AppendCommands(commands) ? 1U : 0U;",
            ]:
                self.assertIn(expected, source_content)

            self.assertIn(map_content["mappingHash"], header_content)
            self.assertIn(map_content["mappingHash"], source_content)
            self.assertEqual(header_content.count("static constexpr std::string_view MappingHash() noexcept"), 3)

            self.assertEqual(map_content["schemaVersion"], 1)
            self.assertTrue(map_content["mappingHash"])
            self.assertEqual(map_content["window"]["source"], "window.json")
            self.assertEqual(len(map_content["pages"]), 2)
            self.assertEqual(len(map_content["reticles"]), 5)
            self.assertEqual(len(map_content["templates"]), 1)
            self.assertEqual(len(map_content["blinkTypes"]), 1)
            self.assertEqual(len(map_content["strobes"]), 2)
            self.assertEqual(len(map_content["primitives"]), 9)
            self.assertTrue(all("strobe" not in row for row in map_content["pages"]))
            self.assertTrue(any(row["strobeName"] == "Default" and row["defaultActive"] for row in map_content["strobes"]))
            self.assertTrue(any(row["strobeName"] == "Strobe1" and not row["defaultActive"] for row in map_content["strobes"]))
            self.assertTrue(any(row["reticleId"] == "radar_strobe_default" and row["source"] == "strobe"
                                for row in map_content["reticles"]))
            self.assertTrue(any(row["reticleId"] == "radar_strobe_1" and row["source"] == "strobe"
                                for row in map_content["reticles"]))
            primitive_ids = [row["primitiveId"] for row in map_content["primitives"]]
            self.assertEqual(primitive_ids.count("status_value"), 2)
            self.assertIn("shape", primitive_ids)
            self.assertIn("systemStatus_value", primitive_ids)
            self.assertIn("cursor_line", primitive_ids)
            self.assertIn("marker_label", primitive_ids)

    def test_template_based_strobe_without_explicit_id_uses_template_id_for_runtime_bindings(self) -> None:
        with tempfile.TemporaryDirectory() as temp_dir:
            root = Path(temp_dir)
            template_dir = root / "reticles"
            template_dir.mkdir()

            (template_dir / "cursor_template.json").write_text(
                json.dumps(
                    {
                        "id": "cursor_template",
                        "elements": [
                            {"id": "cursor_line", "type": "line", "exposed": True},
                        ],
                    }
                ),
                encoding="utf-8",
            )

            page = root / "radar_page.json"
            page.write_text(
                json.dumps(
                    {
                        "name": "Radar",
                        "layers": [{"id": "default"}],
                        "activeStrobe": "Default",
                        "strobes": [
                            {
                                "name": "Default",
                                "template": "cursor_template",
                            }
                        ],
                    }
                ),
                encoding="utf-8",
            )

            window = root / "window.json"
            window.write_text(
                json.dumps(
                    {
                        "title": "Cockpit",
                        "reticleLibraryFolder": "reticles",
                        "pages": [page.name],
                    }
                ),
                encoding="utf-8",
            )

            output_header = root / "GeneratedUi.h"
            output_source = root / "GeneratedUi.cpp"
            output_map = root / "GeneratedUi.generated.map"

            subprocess.run(
                [
                    sys.executable,
                    str(self.generator),
                    "--window-json",
                    str(window),
                    "--output-header",
                    str(output_header),
                    "--output-source",
                    str(output_source),
                    "--output-map",
                    str(output_map),
                    "--namespace",
                    "generated_ui",
                    "--header-include",
                    "GeneratedUi.h",
                ],
                check=True,
            )

            source_content = output_source.read_text(encoding="utf-8")
            map_content = json.loads(output_map.read_text(encoding="utf-8"))

            self.assertIn('mfd::client::Reticle("Radar", "cursor_template", ', source_content)
            self.assertEqual(map_content["reticles"][0]["reticleId"], "cursor_template")
            self.assertEqual(map_content["reticles"][0]["source"], "strobe")
            self.assertEqual(map_content["strobes"][0]["reticleId"], "cursor_template")

    def test_generates_primitive_specialized_accessors_for_static_and_dynamic_handles(self) -> None:
        with tempfile.TemporaryDirectory() as temp_dir:
            root = Path(temp_dir)
            template_dir = root / "reticles"
            template_dir.mkdir()

            (template_dir / "geometry_template.json").write_text(
                json.dumps(
                    {
                        "id": "geometry_template",
                        "elements": [
                            {"id": "track_label", "type": "text"},
                            {"id": "heading_line", "type": "line", "exposed": True},
                            {"id": "cursor_circle", "type": "circle", "exposed": True},
                            {"id": "scope_ring", "type": "ring", "exposed": True},
                            {"id": "lock_box", "type": "rectangle", "exposed": True},
                            {"id": "warning_triangle", "type": "triangle", "exposed": True},
                            {"id": "route_polyline", "type": "polyline", "exposed": True},
                            {"id": "overlay_image", "type": "image", "exposed": True},
                        ],
                    }
                ),
                encoding="utf-8",
            )

            page = root / "page.json"
            page.write_text(
                json.dumps(
                    {
                        "name": "Radar",
                        "layers": [{"id": "default"}],
                        "dynamicReticleBindings": [
                            {"templateId": "geometry_template", "layerId": "default", "orderInLayer": 0}
                        ],
                        "staticReticles": [
                            {
                                "id": "geometry_widget",
                                "template": "geometry_template",
                                "layerId": "default",
                            },
                            {
                                "id": "geometry_panel",
                                "layerId": "default",
                                "elements": [
                                    {"id": "ellipse_zone", "type": "ellipse", "exposed": True},
                                    {"id": "square_marker", "type": "square", "exposed": True},
                                    {"id": "diamond_cue", "type": "diamond", "exposed": True},
                                    {"id": "guide_bezier", "type": "bezier", "exposed": True},
                                    {"id": "scan_arc", "type": "arc", "exposed": True},
                                    {"id": "panel_image", "type": "image", "exposed": True},
                                    {"id": "mission_time", "type": "time"},
                                ],
                            },
                        ],
                    }
                ),
                encoding="utf-8",
            )

            window = root / "window.json"
            window.write_text(
                json.dumps(
                    {
                        "title": "Cockpit",
                        "reticleLibraryFolder": "reticles",
                        "pages": [page.name],
                    }
                ),
                encoding="utf-8",
            )

            output_header = root / "GeneratedUi.h"
            output_source = root / "GeneratedUi.cpp"
            output_map = root / "GeneratedUi.generated.map"

            subprocess.run(
                [
                    sys.executable,
                    str(self.generator),
                    "--window-json",
                    str(window),
                    "--output-header",
                    str(output_header),
                    "--output-source",
                    str(output_source),
                    "--output-map",
                    str(output_map),
                    "--namespace",
                    "generated_ui",
                    "--header-include",
                    "GeneratedUi.h",
                ],
                check=True,
            )

            header_content = output_header.read_text(encoding="utf-8")
            source_content = output_source.read_text(encoding="utf-8")
            map_content = json.loads(output_map.read_text(encoding="utf-8"))

            for expected in [
                "class GeometryTemplateDynamicReticle final : private mfd::client::DynamicReticle",
                "using TriangleHandle = mfd::client::TriangleHandle;",
                "using PolylineHandle = mfd::client::PolylineHandle;",
                "using BezierHandle = mfd::client::BezierHandle;",
                "using ArcHandle = mfd::client::ArcHandle;",
                "using ImageHandle = mfd::client::ImageHandle;",
                "TextHandle& TrackLabel() noexcept;",
                "LineHandle& HeadingLine() noexcept;",
                "CircleHandle& CursorCircle() noexcept;",
                "RingHandle& ScopeRing() noexcept;",
                "RectangleHandle& LockBox() noexcept;",
                "TriangleHandle& WarningTriangle() noexcept;",
                "PolylineHandle& RoutePolyline() noexcept;",
                "ImageHandle& OverlayImage() noexcept;",
                "class RadarGeometryWidgetReticle final : private mfd::client::Reticle",
                "class RadarGeometryPanelReticle final : private mfd::client::Reticle",
                "EllipseHandle& EllipseZone() noexcept;",
                "SquareHandle& SquareMarker() noexcept;",
                "DiamondHandle& DiamondCue() noexcept;",
                "BezierHandle& GuideBezier() noexcept;",
                "ArcHandle& ScanArc() noexcept;",
                "ImageHandle& PanelImage() noexcept;",
                "TimeHandle& MissionTime() noexcept;",
            ]:
                self.assertIn(expected, header_content)

            self.assertNotIn("void ClearDirty() noexcept;", header_content)
            self.assertNotIn("void Reset() noexcept;", header_content)

            for expected in [
                'headingLine_(MutableDesiredPatch(), DirtyFlag(), "heading_line", ',
                'cursorCircle_(MutableDesiredPatch(), DirtyFlag(), "cursor_circle", ',
                'scopeRing_(MutableDesiredPatch(), DirtyFlag(), "scope_ring", ',
                'lockBox_(MutableDesiredPatch(), DirtyFlag(), "lock_box", ',
                'warningTriangle_(MutableDesiredPatch(), DirtyFlag(), "warning_triangle", ',
                'routePolyline_(MutableDesiredPatch(), DirtyFlag(), "route_polyline", ',
                'overlayImage_(MutableDesiredPatch(), DirtyFlag(), "overlay_image", ',
                'ellipseZone_(MutableDesiredPatch(), DirtyFlag(), "ellipse_zone", ',
                'squareMarker_(MutableDesiredPatch(), DirtyFlag(), "square_marker", ',
                'diamondCue_(MutableDesiredPatch(), DirtyFlag(), "diamond_cue", ',
                'guideBezier_(MutableDesiredPatch(), DirtyFlag(), "guide_bezier", ',
                'scanArc_(MutableDesiredPatch(), DirtyFlag(), "scan_arc", ',
                'panelImage_(MutableDesiredPatch(), DirtyFlag(), "panel_image", ',
                'missionTime_(MutableDesiredPatch(), DirtyFlag(), "mission_time", ',
            ]:
                self.assertIn(expected, source_content)

            self.assertNotIn("void RadarMockupPage::ClearDirty() noexcept", source_content)
            self.assertNotIn("void CockpitMockupUi::ClearDirty() noexcept", source_content)
            self.assertNotIn("void CockpitMockupUi::Reset() noexcept", source_content)
            self.assertNotIn("strobe.Reset();", source_content)
            self.assertNotIn("window_.Reset();", source_content)

            self.assertEqual(len(map_content["templates"]), 1)
            self.assertEqual(len(map_content["reticles"]), 2)
            primitive_ids = [row["primitiveId"] for row in map_content["primitives"]]
            for primitive_id in [
                "warning_triangle",
                "route_polyline",
                "overlay_image",
                "guide_bezier",
                "scan_arc",
                "panel_image",
            ]:
                self.assertIn(primitive_id, primitive_ids)

    def test_generates_dynamic_accessors_only_for_templates_selected_on_each_page(self) -> None:
        with tempfile.TemporaryDirectory() as temp_dir:
            root = Path(temp_dir)
            template_dir = root / "reticles"
            template_dir.mkdir()

            (template_dir / "alpha_template.json").write_text(
                json.dumps(
                    {
                        "id": "alpha_template",
                        "elements": [{"id": "alpha_text", "type": "text"}],
                    }
                ),
                encoding="utf-8",
            )
            (template_dir / "cursor_template.json").write_text(
                json.dumps(
                    {
                        "id": "cursor_template",
                        "elements": [
                            {"id": "cursor_line", "type": "line", "exposed": True},
                        ],
                    }
                ),
                encoding="utf-8",
            )
            (template_dir / "beta_template.json").write_text(
                json.dumps(
                    {
                        "id": "beta_template",
                        "elements": [{"id": "beta_text", "type": "text"}],
                    }
                ),
                encoding="utf-8",
            )

            alpha_page = root / "alpha_page.json"
            alpha_page.write_text(
                json.dumps(
                    {
                        "name": "Alpha",
                        "layers": [{"id": "default"}],
                        "dynamicReticleBindings": [
                            {"templateId": "alpha_template", "layerId": "default", "orderInLayer": 0}
                        ],
                    }
                ),
                encoding="utf-8",
            )

            beta_page = root / "beta_page.json"
            beta_page.write_text(
                json.dumps(
                    {
                        "name": "Beta",
                        "layers": [{"id": "default"}],
                        "dynamicReticleBindings": [
                            {"templateId": "beta_template", "layerId": "default", "orderInLayer": 0}
                        ],
                    }
                ),
                encoding="utf-8",
            )

            window = root / "window.json"
            window.write_text(
                json.dumps(
                    {
                        "title": "Selective",
                        "reticleLibraryFolder": "reticles",
                        "pages": [alpha_page.name, beta_page.name],
                    }
                ),
                encoding="utf-8",
            )

            output_header = root / "GeneratedUi.h"
            output_source = root / "GeneratedUi.cpp"
            output_map = root / "GeneratedUi.generated.map"

            subprocess.run(
                [
                    sys.executable,
                    str(self.generator),
                    "--window-json",
                    str(window),
                    "--output-header",
                    str(output_header),
                    "--output-source",
                    str(output_source),
                    "--output-map",
                    str(output_map),
                    "--namespace",
                    "generated_ui",
                    "--header-include",
                    "GeneratedUi.h",
                ],
                check=True,
            )

            header_content = output_header.read_text(encoding="utf-8")
            source_content = output_source.read_text(encoding="utf-8")
            map_content = json.loads(output_map.read_text(encoding="utf-8"))

            self.assertIn("class AlphaTemplateDynamicReticle final : private mfd::client::DynamicReticle", header_content)
            self.assertIn("class BetaTemplateDynamicReticle final : private mfd::client::DynamicReticle", header_content)
            self.assertIn("AlphaTemplateDynamicReticleSet& DynamicAlphaTemplate() noexcept;", header_content)
            self.assertIn("BetaTemplateDynamicReticleSet& DynamicBetaTemplate() noexcept;", header_content)

            self.assertIn(
                "AlphaTemplateDynamicReticleSet& AlphaMockupPage::DynamicAlphaTemplate() noexcept",
                source_content,
            )
            self.assertNotIn(
                "BetaTemplateDynamicReticleSet& AlphaMockupPage::DynamicBetaTemplate() noexcept",
                source_content,
            )
            self.assertIn(
                "BetaTemplateDynamicReticleSet& BetaMockupPage::DynamicBetaTemplate() noexcept",
                source_content,
            )
            self.assertNotIn(
                "AlphaTemplateDynamicReticleSet& BetaMockupPage::DynamicAlphaTemplate() noexcept",
                source_content,
            )

            self.assertEqual({row["templateId"] for row in map_content["templates"]}, {"alpha_template", "beta_template"})

    def test_omits_dynamic_generation_when_page_does_not_configure_dynamic_templates(self) -> None:
        with tempfile.TemporaryDirectory() as temp_dir:
            root = Path(temp_dir)
            template_dir = root / "reticles"
            template_dir.mkdir()

            (template_dir / "alpha_template.json").write_text(
                json.dumps(
                    {
                        "id": "alpha_template",
                        "elements": [{"id": "alpha_text", "type": "text"}],
                    }
                ),
                encoding="utf-8",
            )

            page = root / "page.json"
            page.write_text(
                json.dumps(
                    {
                        "name": "Alpha",
                        "layers": [{"id": "default"}],
                    }
                ),
                encoding="utf-8",
            )

            window = root / "window.json"
            window.write_text(
                json.dumps(
                    {
                        "title": "Selective",
                        "reticleLibraryFolder": "reticles",
                        "pages": [page.name],
                    }
                ),
                encoding="utf-8",
            )

            output_header = root / "GeneratedUi.h"
            output_source = root / "GeneratedUi.cpp"
            output_map = root / "GeneratedUi.generated.map"

            subprocess.run(
                [
                    sys.executable,
                    str(self.generator),
                    "--window-json",
                    str(window),
                    "--output-header",
                    str(output_header),
                    "--output-source",
                    str(output_source),
                    "--output-map",
                    str(output_map),
                ],
                check=True,
            )

            header_content = output_header.read_text(encoding="utf-8")
            source_content = output_source.read_text(encoding="utf-8")
            map_content = json.loads(output_map.read_text(encoding="utf-8"))

            self.assertNotIn("AlphaTemplateDynamicReticle", header_content)
            self.assertNotIn("DynamicAlphaTemplate()", header_content)
            self.assertNotIn("DynamicAlphaTemplate()", source_content)
            self.assertEqual(map_content["templates"], [])

    def test_rejects_page_without_layers(self) -> None:
        with tempfile.TemporaryDirectory() as temp_dir:
            root = Path(temp_dir)
            page = root / "page.json"
            page.write_text(json.dumps({"name": "Alpha"}), encoding="utf-8")
            window = root / "window.json"
            window.write_text(json.dumps({"pages": [page.name]}), encoding="utf-8")
            output_map = root / "GeneratedUi.generated.map"

            completed = subprocess.run(
                [
                    sys.executable,
                    str(self.generator),
                    "--window-json",
                    str(window),
                    "--output-header",
                    str(root / "GeneratedUi.h"),
                    "--output-source",
                    str(root / "GeneratedUi.cpp"),
                    "--output-map",
                    str(output_map),
                ],
                check=False,
                capture_output=True,
                text=True,
            )

            self.assertNotEqual(completed.returncode, 0)
            self.assertIn("Page layers must be a non-empty JSON array", completed.stderr)

    def test_rejects_static_reticle_without_layer_id(self) -> None:
        with tempfile.TemporaryDirectory() as temp_dir:
            root = Path(temp_dir)
            page = root / "page.json"
            page.write_text(
                json.dumps(
                    {
                        "name": "Radar",
                        "layers": [{"id": "default"}],
                        "staticReticles": [
                            {
                                "id": "track_box",
                                "elements": [{"id": "shape", "type": "line"}],
                            }
                        ],
                    }
                ),
                encoding="utf-8",
            )
            window = root / "window.json"
            window.write_text(json.dumps({"pages": [page.name]}), encoding="utf-8")
            output_map = root / "GeneratedUi.generated.map"

            completed = subprocess.run(
                [
                    sys.executable,
                    str(self.generator),
                    "--window-json",
                    str(window),
                    "--output-header",
                    str(root / "GeneratedUi.h"),
                    "--output-source",
                    str(root / "GeneratedUi.cpp"),
                    "--output-map",
                    str(output_map),
                ],
                check=False,
                capture_output=True,
                text=True,
            )

            self.assertNotEqual(completed.returncode, 0)
            self.assertIn("Static reticle 'track_box' must define a non-empty layerId", completed.stderr)

    def test_rejects_dynamic_binding_with_unknown_layer(self) -> None:
        with tempfile.TemporaryDirectory() as temp_dir:
            root = Path(temp_dir)
            template_dir = root / "reticles"
            template_dir.mkdir()
            (template_dir / "track_template.json").write_text(
                json.dumps({"id": "track_template", "elements": [{"id": "shape", "type": "line"}]}),
                encoding="utf-8",
            )

            page = root / "page.json"
            page.write_text(
                json.dumps(
                    {
                        "name": "Radar",
                        "layers": [{"id": "default"}],
                        "dynamicReticleBindings": [
                            {"templateId": "track_template", "layerId": "overlay", "orderInLayer": 0}
                        ],
                    }
                ),
                encoding="utf-8",
            )
            window = root / "window.json"
            window.write_text(
                json.dumps({"reticleLibraryFolder": "reticles", "pages": [page.name]}),
                encoding="utf-8",
            )
            output_map = root / "GeneratedUi.generated.map"

            completed = subprocess.run(
                [
                    sys.executable,
                    str(self.generator),
                    "--window-json",
                    str(window),
                    "--output-header",
                    str(root / "GeneratedUi.h"),
                    "--output-source",
                    str(root / "GeneratedUi.cpp"),
                    "--output-map",
                    str(output_map),
                ],
                check=False,
                capture_output=True,
                text=True,
            )

            self.assertNotEqual(completed.returncode, 0)
            self.assertIn("references unknown runtime layer 'overlay'", completed.stderr)

    def test_rejects_duplicate_dynamic_binding_order_within_one_layer(self) -> None:
        with tempfile.TemporaryDirectory() as temp_dir:
            root = Path(temp_dir)
            template_dir = root / "reticles"
            template_dir.mkdir()
            (template_dir / "alpha_template.json").write_text(
                json.dumps({"id": "alpha_template", "elements": [{"id": "shape", "type": "line"}]}),
                encoding="utf-8",
            )
            (template_dir / "beta_template.json").write_text(
                json.dumps({"id": "beta_template", "elements": [{"id": "shape", "type": "line"}]}),
                encoding="utf-8",
            )

            page = root / "page.json"
            page.write_text(
                json.dumps(
                    {
                        "name": "Radar",
                        "layers": [{"id": "default"}],
                        "dynamicReticleBindings": [
                            {"templateId": "alpha_template", "layerId": "default", "orderInLayer": 0},
                            {"templateId": "beta_template", "layerId": "default", "orderInLayer": 0},
                        ],
                    }
                ),
                encoding="utf-8",
            )
            window = root / "window.json"
            window.write_text(
                json.dumps({"reticleLibraryFolder": "reticles", "pages": [page.name]}),
                encoding="utf-8",
            )
            output_map = root / "GeneratedUi.generated.map"

            completed = subprocess.run(
                [
                    sys.executable,
                    str(self.generator),
                    "--window-json",
                    str(window),
                    "--output-header",
                    str(root / "GeneratedUi.h"),
                    "--output-source",
                    str(root / "GeneratedUi.cpp"),
                    "--output-map",
                    str(output_map),
                ],
                check=False,
                capture_output=True,
                text=True,
            )

            self.assertNotEqual(completed.returncode, 0)
            self.assertIn("Duplicate page dynamic binding orderInLayer 0 on layer 'default'", completed.stderr)



    def test_detects_single_text_primitive_without_suffix_hint(self) -> None:
        with tempfile.TemporaryDirectory() as temp_dir:
            root = Path(temp_dir)
            page = root / "page.json"
            page.write_text(
                json.dumps(
                    {
                        "name": "Main",
                        "layers": [{"id": "default"}],
                        "staticReticles": [
                            {
                                "id": "multi_element_status",
                                "layerId": "default",
                                "elements": [
                                    {"id": "label", "type": "text"},
                                    {"id": "shape_one", "type": "line"},
                                    {"id": "shape_two", "type": "line"},
                                ],
                            }
                        ],
                    }
                ),
                encoding="utf-8",
            )
            window = root / "window.json"
            window.write_text(json.dumps({"pages": [page.name]}), encoding="utf-8")

            output_header = root / "GeneratedUi.h"
            output_source = root / "GeneratedUi.cpp"
            output_map = root / "GeneratedUi.generated.map"

            subprocess.run(
                [
                    sys.executable,
                    str(self.generator),
                    "--window-json",
                    str(window),
                    "--output-header",
                    str(output_header),
                    "--output-source",
                    str(output_source),
                    "--output-map",
                    str(output_map),
                ],
                check=True,
            )

            header_content = output_header.read_text(encoding="utf-8")
            self.assertIn("MainMultiElementStatusReticle multiElementStatus;", header_content)
            self.assertIn("TextHandle& Label() noexcept;", header_content)

    def test_mapping_does_not_invent_default_page_when_window_json_omits_it(self) -> None:
        with tempfile.TemporaryDirectory() as temp_dir:
            root = Path(temp_dir)
            page = root / "page.json"
            page.write_text(json.dumps({"name": "Main", "layers": [{"id": "default"}]}), encoding="utf-8")
            window = root / "window.json"
            window.write_text(json.dumps({"pages": [page.name]}), encoding="utf-8")

            output_header = root / "GeneratedUi.h"
            output_source = root / "GeneratedUi.cpp"
            output_map = root / "GeneratedUi.generated.map"

            subprocess.run(
                [
                    sys.executable,
                    str(self.generator),
                    "--window-json",
                    str(window),
                    "--output-header",
                    str(output_header),
                    "--output-source",
                    str(output_source),
                    "--output-map",
                    str(output_map),
                ],
                check=True,
            )

            map_content = json.loads(output_map.read_text(encoding="utf-8"))
            self.assertEqual(len(map_content["pages"]), 1)
            self.assertFalse(map_content["pages"][0]["defaultPage"])

    def test_print_inputs_lists_window_and_page_files(self) -> None:
        with tempfile.TemporaryDirectory() as temp_dir:
            root = Path(temp_dir)
            page = root / "page.json"
            page.write_text(json.dumps({"name": "Main", "layers": [{"id": "default"}]}), encoding="utf-8")
            window = root / "window.json"
            window.write_text(json.dumps({"pages": [page.name]}), encoding="utf-8")
            output_map = root / "unused.generated.map"

            completed = subprocess.run(
                [
                    sys.executable,
                    str(self.generator),
                    "--window-json",
                    str(window),
                    "--output-header",
                    str(root / "unused.h"),
                    "--output-source",
                    str(root / "unused.cpp"),
                    "--output-map",
                    str(output_map),
                    "--print-inputs",
                ],
                check=True,
                capture_output=True,
                text=True,
            )

            output_lines = [line.strip() for line in completed.stdout.splitlines() if line.strip()]
            normalized_lines = {line.replace("\\", "/") for line in output_lines}
            self.assertIn(str(window.resolve()).replace("\\", "/"), normalized_lines)
            self.assertIn(str(page.resolve()).replace("\\", "/"), normalized_lines)

    def test_requires_output_map_argument(self) -> None:
        with tempfile.TemporaryDirectory() as temp_dir:
            root = Path(temp_dir)
            page = root / "page.json"
            page.write_text(json.dumps({"name": "Main", "layers": [{"id": "default"}]}), encoding="utf-8")
            window = root / "window.json"
            window.write_text(json.dumps({"pages": [page.name]}), encoding="utf-8")
            output_map = root / "GeneratedUi.generated.map"

            completed = subprocess.run(
                [
                    sys.executable,
                    str(self.generator),
                    "--window-json",
                    str(window),
                    "--output-header",
                    str(root / "GeneratedUi.h"),
                    "--output-source",
                    str(root / "GeneratedUi.cpp"),
                ],
                check=False,
                capture_output=True,
                text=True,
            )

            self.assertNotEqual(completed.returncode, 0)
            self.assertIn("--output-map", completed.stderr)

    def test_rejects_invalid_namespace(self) -> None:
        with tempfile.TemporaryDirectory() as temp_dir:
            root = Path(temp_dir)
            page = root / "page.json"
            page.write_text(json.dumps({"name": "Main", "layers": [{"id": "default"}]}), encoding="utf-8")
            window = root / "window.json"
            window.write_text(json.dumps({"pages": [page.name]}), encoding="utf-8")
            output_map = root / "GeneratedUi.generated.map"

            completed = subprocess.run(
                [
                    sys.executable,
                    str(self.generator),
                    "--window-json",
                    str(window),
                    "--output-header",
                    str(root / "GeneratedUi.h"),
                    "--output-source",
                    str(root / "GeneratedUi.cpp"),
                    "--output-map",
                    str(output_map),
                    "--namespace",
                    "invalid-namespace",
                ],
                check=False,
                capture_output=True,
                text=True,
            )

            self.assertNotEqual(completed.returncode, 0)
            self.assertIn("Invalid C++ namespace", completed.stderr)

    def test_rejects_duplicate_generated_page_names(self) -> None:
        with tempfile.TemporaryDirectory() as temp_dir:
            root = Path(temp_dir)
            page_one = root / "page_one.json"
            page_two = root / "page_two.json"
            page_one.write_text(json.dumps({"name": "Radar Main", "layers": [{"id": "default"}]}), encoding="utf-8")
            page_two.write_text(json.dumps({"name": "Radar_Main", "layers": [{"id": "default"}]}), encoding="utf-8")
            window = root / "window.json"
            window.write_text(json.dumps({"pages": [page_one.name, page_two.name]}), encoding="utf-8")
            output_map = root / "GeneratedUi.generated.map"

            completed = subprocess.run(
                [
                    sys.executable,
                    str(self.generator),
                    "--window-json",
                    str(window),
                    "--output-header",
                    str(root / "GeneratedUi.h"),
                    "--output-source",
                    str(root / "GeneratedUi.cpp"),
                    "--output-map",
                    str(output_map),
                ],
                check=False,
                capture_output=True,
                text=True,
            )

            self.assertNotEqual(completed.returncode, 0)
            self.assertIn("Duplicate generated page class name", completed.stderr)

    def test_rejects_duplicate_generated_static_reticle_names(self) -> None:
        with tempfile.TemporaryDirectory() as temp_dir:
            root = Path(temp_dir)
            page = root / "page.json"
            page.write_text(
                json.dumps(
                    {
                        "name": "Radar",
                        "layers": [{"id": "default"}],
                        "staticReticles": [
                            {
                                "id": "lock-box",
                                "layerId": "default",
                                "elements": [{"id": "left_value", "type": "text"}],
                            },
                            {
                                "id": "lock_box",
                                "layerId": "default",
                                "elements": [{"id": "right_value", "type": "text"}],
                            },
                        ],
                    }
                ),
                encoding="utf-8",
            )
            window = root / "window.json"
            window.write_text(json.dumps({"pages": [page.name]}), encoding="utf-8")
            output_map = root / "GeneratedUi.generated.map"

            completed = subprocess.run(
                [
                    sys.executable,
                    str(self.generator),
                    "--window-json",
                    str(window),
                    "--output-header",
                    str(root / "GeneratedUi.h"),
                    "--output-source",
                    str(root / "GeneratedUi.cpp"),
                    "--output-map",
                    str(output_map),
                ],
                check=False,
                capture_output=True,
                text=True,
            )

            self.assertNotEqual(completed.returncode, 0)
            self.assertIn("Duplicate generated reticle class name", completed.stderr)

    def test_rejects_duplicate_generated_primitive_accessor_names(self) -> None:
        with tempfile.TemporaryDirectory() as temp_dir:
            root = Path(temp_dir)
            page = root / "page.json"
            page.write_text(
                json.dumps(
                    {
                        "name": "Radar",
                        "layers": [{"id": "default"}],
                        "staticReticles": [
                            {
                                "id": "geometry_panel",
                                "layerId": "default",
                                "elements": [
                                    {"id": "track-label", "type": "text", "exposed": True},
                                    {"id": "track_label", "type": "line", "exposed": True},
                                ],
                            }
                        ],
                    }
                ),
                encoding="utf-8",
            )
            window = root / "window.json"
            window.write_text(json.dumps({"pages": [page.name]}), encoding="utf-8")
            output_map = root / "GeneratedUi.generated.map"

            completed = subprocess.run(
                [
                    sys.executable,
                    str(self.generator),
                    "--window-json",
                    str(window),
                    "--output-header",
                    str(root / "GeneratedUi.h"),
                    "--output-source",
                    str(root / "GeneratedUi.cpp"),
                    "--output-map",
                    str(output_map),
                ],
                check=False,
                capture_output=True,
                text=True,
            )

            self.assertNotEqual(completed.returncode, 0)
            self.assertIn("Duplicate generated primitive accessor name", completed.stderr)

    def test_requires_force_flag_to_overwrite_existing_outputs(self) -> None:
        with tempfile.TemporaryDirectory() as temp_dir:
            root = Path(temp_dir)
            page = root / "page.json"
            page.write_text(json.dumps({"name": "Main", "layers": [{"id": "default"}]}), encoding="utf-8")
            window = root / "window.json"
            window.write_text(json.dumps({"pages": [page.name]}), encoding="utf-8")
            output_header = root / "GeneratedUi.h"
            output_source = root / "GeneratedUi.cpp"
            output_map = root / "GeneratedUi.generated.map"
            output_header.write_text("// existing", encoding="utf-8")
            output_source.write_text("// existing", encoding="utf-8")
            output_map.write_text("// existing", encoding="utf-8")

            completed = subprocess.run(
                [
                    sys.executable,
                    str(self.generator),
                    "--window-json",
                    str(window),
                    "--output-header",
                    str(output_header),
                    "--output-source",
                    str(output_source),
                    "--output-map",
                    str(output_map),
                ],
                check=False,
                capture_output=True,
                text=True,
            )

            self.assertNotEqual(completed.returncode, 0)
            self.assertIn("Refusing to overwrite existing output file(s)", completed.stderr)

            subprocess.run(
                [
                    sys.executable,
                    str(self.generator),
                    "--window-json",
                    str(window),
                    "--output-header",
                    str(output_header),
                    "--output-source",
                    str(output_source),
                    "--output-map",
                    str(output_map),
                    "--force-overwrite",
                ],
                check=True,
            )

    def test_primitive_baseline_initializer_uses_model_defaults_when_json_omits_fields(self) -> None:
        with tempfile.TemporaryDirectory() as temp_dir:
            root = Path(temp_dir)
            page = root / "page.json"
            page.write_text(
                json.dumps(
                    {
                        "name": "Radar",
                        "layers": [{"id": "default"}],
                        "staticReticles": [
                            {
                                "id": "geometry_panel",
                                "layerId": "default",
                                "elements": [
                                    {"id": "bare_circle", "type": "circle", "exposed": True},
                                    {"id": "bare_ring", "type": "ring", "exposed": True},
                                    {"id": "bare_rectangle", "type": "rectangle", "exposed": True},
                                    {"id": "bare_square", "type": "square", "exposed": True},
                                    {"id": "bare_diamond", "type": "diamond", "exposed": True},
                                    {"id": "bare_arc", "type": "arc", "exposed": True},
                                ],
                            },
                        ],
                    }
                ),
                encoding="utf-8",
            )

            window = root / "window.json"
            window.write_text(json.dumps({"pages": [page.name]}), encoding="utf-8")

            output_header = root / "GeneratedUi.h"
            output_source = root / "GeneratedUi.cpp"
            output_map = root / "GeneratedUi.generated.map"

            subprocess.run(
                [
                    sys.executable,
                    str(self.generator),
                    "--window-json",
                    str(window),
                    "--output-header",
                    str(output_header),
                    "--output-source",
                    str(output_source),
                    "--output-map",
                    str(output_map),
                ],
                check=True,
            )

            source_content = output_source.read_text(encoding="utf-8")

            self.assertIn(
                f'bareCircle_(MutableDesiredPatch(), DirtyFlag(), "bare_circle", ',
                source_content,
            )
            self.assertIn(_expected_primitive_baseline(), source_content)
            self.assertNotIn("10.0f", source_content)

            # SquareGeometry/DiamondGeometry's own model default is 0.0208 for
            # both sides, distinct from RectangleGeometry/EllipseGeometry's
            # 0.0417/0.0208 (which PRIMITIVE_BASELINE_DEFAULTS["width"] uses).
            square_diamond_baseline = _expected_primitive_baseline(width=0.0208, height=0.0208)
            self.assertIn(square_diamond_baseline, source_content)
            self.assertEqual(source_content.count(square_diamond_baseline), 2)

    def test_primitive_baseline_initializer_reflects_authored_json_values(self) -> None:
        with tempfile.TemporaryDirectory() as temp_dir:
            root = Path(temp_dir)
            page = root / "page.json"
            page.write_text(
                json.dumps(
                    {
                        "name": "Radar",
                        "layers": [{"id": "default"}],
                        "staticReticles": [
                            {
                                "id": "geometry_panel",
                                "layerId": "default",
                                "elements": [
                                    {"id": "tuned_circle", "type": "circle", "radius": 0.5, "hidden": True, "exposed": True},
                                ],
                            },
                        ],
                    }
                ),
                encoding="utf-8",
            )

            window = root / "window.json"
            window.write_text(json.dumps({"pages": [page.name]}), encoding="utf-8")

            output_header = root / "GeneratedUi.h"
            output_source = root / "GeneratedUi.cpp"
            output_map = root / "GeneratedUi.generated.map"

            subprocess.run(
                [
                    sys.executable,
                    str(self.generator),
                    "--window-json",
                    str(window),
                    "--output-header",
                    str(output_header),
                    "--output-source",
                    str(output_source),
                    "--output-map",
                    str(output_map),
                ],
                check=True,
            )

            source_content = output_source.read_text(encoding="utf-8")

            self.assertIn(_expected_primitive_baseline(visible=False, radius=0.5), source_content)
            self.assertNotIn("10.0f", source_content)

    def test_generated_headers_expose_new_getters_via_using_declarations(self) -> None:
        with tempfile.TemporaryDirectory() as temp_dir:
            root = Path(temp_dir)
            template_dir = root / "reticles"
            template_dir.mkdir()

            (template_dir / "status_template.json").write_text(
                json.dumps({"id": "status_template", "elements": [{"id": "status_value", "type": "text"}]}),
                encoding="utf-8",
            )

            page = root / "page.json"
            page.write_text(
                json.dumps(
                    {
                        "name": "Radar",
                        "layers": [{"id": "default"}],
                        "dynamicReticleBindings": [
                            {"templateId": "status_template", "layerId": "default", "orderInLayer": 0}
                        ],
                        "staticReticles": [
                            {
                                "id": "radar_status",
                                "layerId": "default",
                                "elements": [{"id": "status_caption", "type": "text"}],
                            },
                        ],
                    }
                ),
                encoding="utf-8",
            )

            window = root / "window.json"
            window.write_text(
                json.dumps({"reticleLibraryFolder": "reticles", "pages": [page.name]}),
                encoding="utf-8",
            )

            output_header = root / "GeneratedUi.h"
            output_source = root / "GeneratedUi.cpp"
            output_map = root / "GeneratedUi.generated.map"

            subprocess.run(
                [
                    sys.executable,
                    str(self.generator),
                    "--window-json",
                    str(window),
                    "--output-header",
                    str(output_header),
                    "--output-source",
                    str(output_source),
                    "--output-map",
                    str(output_map),
                ],
                check=True,
            )

            header_content = output_header.read_text(encoding="utf-8")

            for expected in [
                "using mfd::client::Reticle::GetVisible;",
                "using mfd::client::Reticle::GetPosition;",
                "using mfd::client::Reticle::GetRotationDegrees;",
                "using mfd::client::Reticle::GetScale;",
                "using mfd::client::Reticle::GetText;",
                "using mfd::client::DynamicReticle::GetVisible;",
                "using mfd::client::DynamicReticle::GetPosition;",
                "using mfd::client::DynamicReticle::GetRotationDegrees;",
                "using mfd::client::DynamicReticle::GetScale;",
                "using mfd::client::DynamicReticle::GetText;",
            ]:
                self.assertIn(expected, header_content)

    def test_status_wrappers_expose_get_value_symmetric_with_set_value(self) -> None:
        with tempfile.TemporaryDirectory() as temp_dir:
            root = Path(temp_dir)
            template_dir = root / "reticles"
            template_dir.mkdir()

            (template_dir / "status_template.json").write_text(
                json.dumps({"id": "status_template", "elements": [{"id": "status_value", "type": "text"}]}),
                encoding="utf-8",
            )

            page = root / "page.json"
            page.write_text(
                json.dumps(
                    {
                        "name": "Radar",
                        "layers": [{"id": "default"}],
                        "dynamicReticleBindings": [
                            {"templateId": "status_template", "layerId": "default", "orderInLayer": 0}
                        ],
                        "staticReticles": [
                            {
                                "id": "radar_status",
                                "layerId": "default",
                                "elements": [{"id": "status_caption", "type": "text"}],
                            },
                        ],
                    }
                ),
                encoding="utf-8",
            )

            window = root / "window.json"
            window.write_text(
                json.dumps({"reticleLibraryFolder": "reticles", "pages": [page.name]}),
                encoding="utf-8",
            )

            output_header = root / "GeneratedUi.h"
            output_source = root / "GeneratedUi.cpp"
            output_map = root / "GeneratedUi.generated.map"

            subprocess.run(
                [
                    sys.executable,
                    str(self.generator),
                    "--window-json",
                    str(window),
                    "--output-header",
                    str(output_header),
                    "--output-source",
                    str(output_source),
                    "--output-map",
                    str(output_map),
                ],
                check=True,
            )

            header_content = output_header.read_text(encoding="utf-8")
            source_content = output_source.read_text(encoding="utf-8")

            # Every wrapper that exposes SetValue also exposes a symmetric GetValue.
            self.assertEqual(header_content.count("void SetValue(std::string value);"), 2)
            self.assertEqual(header_content.count("std::string_view GetValue() const noexcept;"), 2)

            # GetValue resolves through the typed primitive handle member (const-correct),
            # mirroring the SetValue accessor write, not the reticle-level GetText.
            self.assertIn(
                "std::string_view StatusTemplateDynamicReticle::GetValue() const noexcept",
                source_content,
            )
            self.assertIn("return statusValue_.GetText();", source_content)
            self.assertIn("    StatusValue().SetText(std::move(value));", source_content)
            self.assertIn(
                "std::string_view RadarRadarStatusReticle::GetValue() const noexcept",
                source_content,
            )
            self.assertIn("return statusCaption_.GetText();", source_content)

    def test_dynamic_reticle_constructor_threads_template_baseline(self) -> None:
        with tempfile.TemporaryDirectory() as temp_dir:
            root = Path(temp_dir)
            template_dir = root / "reticles"
            template_dir.mkdir()

            (template_dir / "status_template.json").write_text(
                json.dumps(
                    {
                        "id": "status_template",
                        "hidden": True,
                        "at": [0.1, 0.2],
                        "text": "RDY",
                        "elements": [{"id": "status_value", "type": "text", "exposed": True}],
                    }
                ),
                encoding="utf-8",
            )

            page = root / "page.json"
            page.write_text(
                json.dumps(
                    {
                        "name": "Radar",
                        "layers": [{"id": "default"}],
                        "dynamicReticleBindings": [
                            {"templateId": "status_template", "layerId": "default", "orderInLayer": 0}
                        ],
                        "staticReticles": [],
                    }
                ),
                encoding="utf-8",
            )

            window = root / "window.json"
            window.write_text(
                json.dumps({"reticleLibraryFolder": "reticles", "pages": [page.name]}),
                encoding="utf-8",
            )

            output_header = root / "GeneratedUi.h"
            output_source = root / "GeneratedUi.cpp"
            output_map = root / "GeneratedUi.generated.map"

            subprocess.run(
                [
                    sys.executable,
                    str(self.generator),
                    "--window-json",
                    str(window),
                    "--output-header",
                    str(output_header),
                    "--output-source",
                    str(output_source),
                    "--output-map",
                    str(output_map),
                ],
                check=True,
            )

            source_content = output_source.read_text(encoding="utf-8")

            # The dynamic reticle base constructor receives the authored template
            # baseline (hidden -> visible false, at -> position, text), instead of
            # falling back to the C++ model defaults.
            self.assertIn(
                'mfd::client::DynamicReticle(reticleId, mfd::client::ReticleBaseline '
                '{false, mfd::Vec2 {0.1f, 0.2f}, 0.0f, mfd::Vec2 {1.0f, 1.0f}, "RDY"})',
                source_content,
            )

    def test_strobe_reticle_constructor_threads_template_baseline(self) -> None:
        with tempfile.TemporaryDirectory() as temp_dir:
            root = Path(temp_dir)
            template_dir = root / "reticles"
            template_dir.mkdir()

            # The strobe's reticle is sourced from this template, which defines a
            # non-default reticle-level baseline.
            (template_dir / "cursor_template.json").write_text(
                json.dumps(
                    {
                        "id": "cursor_template",
                        "hidden": True,
                        "at": [0.3, -0.4],
                        "rotationDegrees": 30.0,
                        "scale": [1.5, 2.0],
                        "text": "CUR",
                        "elements": [{"id": "cursor_line", "type": "line", "exposed": True}],
                    }
                ),
                encoding="utf-8",
            )

            page = root / "page.json"
            page.write_text(
                json.dumps(
                    {
                        "name": "Radar",
                        "layers": [{"id": "default"}],
                        "activeStrobe": "Default",
                        "strobes": [
                            {
                                "name": "Default",
                                "id": "radar_strobe_default",
                                "template": "cursor_template",
                                "capture": {"shape": "circle", "radius": 0.09},
                                "magnet": {"enabled": True, "radius": 0.18, "strength": 0.65},
                            },
                        ],
                        "staticReticles": [],
                    }
                ),
                encoding="utf-8",
            )

            window = root / "window.json"
            window.write_text(
                json.dumps({"reticleLibraryFolder": "reticles", "pages": [page.name]}),
                encoding="utf-8",
            )

            output_header = root / "GeneratedUi.h"
            output_source = root / "GeneratedUi.cpp"
            output_map = root / "GeneratedUi.generated.map"

            subprocess.run(
                [
                    sys.executable,
                    str(self.generator),
                    "--window-json",
                    str(window),
                    "--output-header",
                    str(output_header),
                    "--output-source",
                    str(output_source),
                    "--output-map",
                    str(output_map),
                ],
                check=True,
            )

            header_content = output_header.read_text(encoding="utf-8")
            source_content = output_source.read_text(encoding="utf-8")

            # The strobe reticle wrapper threads the authored template baseline
            # (hidden -> visible false, at -> position, rotationDegrees, scale,
            # text) into mfd::client::Reticle instead of the C++ model defaults.
            self.assertIn(
                ', mfd::client::ReticleBaseline '
                '{false, mfd::Vec2 {0.3f, -0.4f}, 30.0f, mfd::Vec2 {1.5f, 2.0f}, "CUR"})',
                source_content,
            )
            self.assertIn("RadarDefaultStrobeReticle::RadarDefaultStrobeReticle() :", source_content)

            # The strobe wrapper still exposes the common read-back getters, but
            # never the forbidden color / line-style getters.
            self.assertIn("using mfd::client::Reticle::GetVisible;", header_content)
            self.assertNotIn("GetColor", header_content)
            self.assertNotIn("GetLineStyle", header_content)

    def test_baseline_parser_rejects_non_finite_and_boolean_numbers(self) -> None:
        with tempfile.TemporaryDirectory() as temp_dir:
            root = Path(temp_dir)
            page = root / "page.json"
            page.write_text(
                json.dumps(
                    {
                        "name": "Radar",
                        "layers": [{"id": "default"}],
                        "staticReticles": [
                            {
                                "id": "geometry_panel",
                                "layerId": "default",
                                "elements": [
                                    # boolean used as a number, NaN, Infinity and a
                                    # non-numeric string must all fall back to defaults.
                                    {"id": "bool_circle", "type": "circle", "radius": True, "exposed": True},
                                    {"id": "broken_ring", "type": "ring", "outerRadius": float("nan"),
                                     "segments": float("inf"), "exposed": True},
                                    {"id": "broken_arc", "type": "arc", "radius": float("inf"),
                                     "segments": 12.5, "exposed": True},
                                    {"id": "text_rect", "type": "rectangle", "width": "wide", "exposed": True},
                                    {"id": "broken_poly", "type": "polyline",
                                     "points": [[0.0, 0.0], [float("nan"), 0.1]], "exposed": True},
                                ],
                            },
                        ],
                    }
                ),
                encoding="utf-8",
            )

            window = root / "window.json"
            window.write_text(json.dumps({"pages": [page.name]}), encoding="utf-8")

            output_header = root / "GeneratedUi.h"
            output_source = root / "GeneratedUi.cpp"
            output_map = root / "GeneratedUi.generated.map"

            subprocess.run(
                [
                    sys.executable,
                    str(self.generator),
                    "--window-json",
                    str(window),
                    "--output-header",
                    str(output_header),
                    "--output-source",
                    str(output_source),
                    "--output-map",
                    str(output_map),
                ],
                check=True,
            )

            source_content = output_source.read_text(encoding="utf-8")

            # No non-finite C++ float literal is ever emitted. float_literal would
            # render a non-finite value as "nan.0f" / "inf.0f" / "-inf.0f"; assert
            # those exact literal forms never appear (a plain "inf"/"nan" substring
            # check would false-match identifiers such as StrobeInfo).
            lowered = source_content.lower()
            self.assertNotIn("nan.0f", lowered)
            self.assertNotIn("inf.0f", lowered)

            # Each invalid value falls back to its model default.
            self.assertIn(
                'boolCircle_(MutableDesiredPatch(), DirtyFlag(), "bool_circle", ',
                source_content,
            )
            self.assertIn(_expected_primitive_baseline(), source_content)  # circle/rect/poly default
            self.assertIn(_expected_primitive_baseline(segments=64), source_content)  # ring default
            self.assertIn(_expected_primitive_baseline(segments=48), source_content)  # arc default


_PRIMITIVE_BASELINE_DEFAULT_VALUES: dict = {
    "visible": True,
    "position": (0.0, 0.0),
    "rotationDegrees": 0.0,
    "scale": (1.0, 1.0),
    "text": "",
    "lineStart": (-0.0208, 0.0),
    "lineEnd": (0.0208, 0.0),
    "radius": 0.0208,
    "innerRadius": 0.0167,
    "outerRadius": 0.0208,
    "width": 0.0417,
    "height": 0.0208,
    "points": (),
    "closed": False,
    "segments": 32,
    "startAngleDegrees": 0.0,
    "endAngleDegrees": 180.0,
}


def _float_literal(value: float) -> str:
    text = f"{value:.8g}"
    if "." not in text and "e" not in text and "E" not in text:
        text += ".0"
    return f"{text}f"


def _vec2_literal(pair: tuple[float, float]) -> str:
    return f"mfd::Vec2 {{{_float_literal(pair[0])}, {_float_literal(pair[1])}}}"


def _points_literal(points: tuple) -> str:
    if not points:
        return "std::vector<mfd::Vec2> {}"
    entries = ", ".join(f"mfd::Vec2 {{{_float_literal(point[0])}, {_float_literal(point[1])}}}" for point in points)
    return f"std::vector<mfd::Vec2> {{{entries}}}"


def _expected_primitive_baseline(**overrides: object) -> str:
    values = dict(_PRIMITIVE_BASELINE_DEFAULT_VALUES)
    values.update(overrides)
    return (
        "mfd::client::PrimitiveBaseline {"
        f"{'true' if values['visible'] else 'false'}, "
        f"{_vec2_literal(values['position'])}, "
        f"{_float_literal(values['rotationDegrees'])}, "
        f"{_vec2_literal(values['scale'])}, "
        f'"{values["text"]}", '
        f"{_vec2_literal(values['lineStart'])}, "
        f"{_vec2_literal(values['lineEnd'])}, "
        f"{_float_literal(values['radius'])}, "
        f"{_float_literal(values['innerRadius'])}, "
        f"{_float_literal(values['outerRadius'])}, "
        f"{_float_literal(values['width'])}, "
        f"{_float_literal(values['height'])}, "
        f"{_points_literal(values['points'])}, "
        f"{'true' if values['closed'] else 'false'}, "
        f"{values['segments']}, "
        f"{_float_literal(values['startAngleDegrees'])}, "
        f"{_float_literal(values['endAngleDegrees'])}"
        "}"
    )


if __name__ == "__main__":
    parsed_args = parse_args()
    GENERATOR_PATH = Path(parsed_args.generator).resolve()
    sys.argv = [sys.argv[0]]
    unittest.main()
