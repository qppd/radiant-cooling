import 'package:flutter/material.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:radiant_cooling/models/telemetry.dart';
import 'package:radiant_cooling/screens/dashboard_screen.dart';
import 'package:radiant_cooling/services/radiant_firebase.dart';

import 'fakes.dart';

void main() {
  Future<void> pumpDashboard(
    WidgetTester tester,
    FakeRadiantFirebase firebase, {
    String? linkedId = 'RADIANT-001',
  }) async {
    tester.view.physicalSize = const Size(800, 2400);
    tester.view.devicePixelRatio = 1.0;
    addTearDown(tester.view.reset);

    await tester.pumpWidget(
      MaterialApp(
        home: Scaffold(
          body: DashboardScreen(firebase: firebase, linkedId: linkedId),
        ),
      ),
    );
    await tester.pump();
    await tester.pump();
  }

  testWidgets('shows the not-linked view when no system is linked', (
    tester,
  ) async {
    await pumpDashboard(tester, FakeRadiantFirebase(), linkedId: null);

    expect(find.text('No system linked yet'), findsOneWidget);
  });

  testWidgets('renders live telemetry, control state, and safety values', (
    tester,
  ) async {
    final firebase = FakeRadiantFirebase(
      heartbeat: const Heartbeat(
        online: true,
        deviceId: 'RADIANT-001',
        ts: 1786119829,
      ),
      monitor: const MonitorTelemetry(
        supplyC: 16.2,
        returnC: 16.8,
        coldestPipeC: 16.2,
        deltaTC: 0.6,
        tempsC: [16.2, 16.8, 17.1, 22.4],
        outdoorTempC: 31.2,
        outdoorDewPointC: 24.5,
        outdoorHumidityPct: 66,
        dewPointC: 18.0,
        waterFloorC: 20.0,
      ),
      chiller: const ChillerTelemetry(waterTempC: 12.4),
      dh: const DhTelemetry(tempC: 26.0, humidityPct: 55),
      dhState: const DhState(on: true),
      chillerState: const ChillerState(pump1On: true, compressorOn: false),
    );
    await pumpDashboard(tester, firebase);

    expect(find.text('Gateway online'), findsOneWidget);
    expect(find.textContaining('System RADIANT-001'), findsOneWidget);

    expect(find.text('31.2 °C'), findsOneWidget);
    expect(find.text('24.5 °C'), findsOneWidget);
    expect(find.text('66 %'), findsOneWidget);

    expect(find.text('16.2 °C'), findsWidgets);
    expect(find.text('16.8 °C'), findsWidgets);
    expect(find.text('0.6 °C'), findsOneWidget);
    expect(find.text('12.4 °C'), findsOneWidget);

    expect(find.text('17.1 °C'), findsOneWidget);
    expect(find.text('22.4 °C'), findsOneWidget);

    expect(find.text('Room climate'), findsOneWidget);
    expect(find.text('PUMP'), findsOneWidget);
    expect(find.text('CHILLER'), findsOneWidget);
    expect(find.text('Compressor'), findsNothing);
    expect(find.text('Dehumidifier'), findsWidgets);
    expect(
      tester.widget<Text>(find.byKey(const ValueKey('pump-state'))).data,
      'ON',
    );
    expect(
      tester.widget<Text>(find.byKey(const ValueKey('chiller-state'))).data,
      'OFF',
    );

    expect(find.text('26.0 °C'), findsOneWidget);
    expect(find.text('55 %'), findsOneWidget);

    expect(find.text('18.0 °C'), findsOneWidget);
    expect(find.text('20.0 °C'), findsOneWidget);

    expect(find.textContaining('device RADIANT-001'), findsOneWidget);
  });

  testWidgets('renders an offline gateway and empty-sensor placeholders', (
    tester,
  ) async {
    final firebase = FakeRadiantFirebase(
      heartbeat: const Heartbeat(online: false, deviceId: 'RADIANT-001'),
      monitor: const MonitorTelemetry(),
      chiller: const ChillerTelemetry(),
      dh: const DhTelemetry(),
      dhState: const DhState(),
      chillerState: const ChillerState(),
    );
    await pumpDashboard(tester, firebase);

    expect(find.text('Gateway offline'), findsOneWidget);
    expect(find.text('No pipe readings yet'), findsOneWidget);
    expect(find.text('—'), findsWidgets);
  });

  testWidgets('manual mode exposes PUMP, CHILLER and DEHUMIDIFIER controls', (
    tester,
  ) async {
    final firebase = FakeRadiantFirebase(
      // What the app just commanded...
      controlState: const ControlState(
        mode: 'manual',
        compressorOn: true,
        outgoingPumpOn: false,
        dehumidifierOn: true,
      ),
      // ...versus the gateway's last telemetry snapshot.
      monitor: const MonitorTelemetry(pumpsOn: false, mode: 'auto'),
      heartbeat: const Heartbeat(online: true, deviceId: 'RADIANT-001'),
      chillerState: const ChillerState(compressorOn: false, pump1On: true),
      dhState: const DhState(on: false),
    );
    await pumpDashboard(tester, firebase);

    expect(
      tester
          .widget<ChoiceChip>(find.byKey(const ValueKey('pump-manual')))
          .selected,
      isTrue,
    );
    expect(
      tester
          .widget<ChoiceChip>(find.byKey(const ValueKey('chiller-manual')))
          .selected,
      isTrue,
    );
    expect(
      tester
          .widget<ChoiceChip>(find.byKey(const ValueKey('dehumidifier-manual')))
          .selected,
      isTrue,
    );

    expect(
      tester.widget<Text>(find.byKey(const ValueKey('pump-state'))).data,
      'OFF',
    );
    expect(
      tester.widget<Text>(find.byKey(const ValueKey('chiller-state'))).data,
      'ON',
    );
    expect(
      tester
          .widget<Text>(find.byKey(const ValueKey('dehumidifier-state')))
          .data,
      'ON',
    );

    // PUMP is off, so ON is offered; CHILLER and DEHUMIDIFIER are on, so OFF.
    expect(
      tester
          .widget<OutlinedButton>(find.byKey(const ValueKey('pump-on')))
          .onPressed,
      isNotNull,
    );
    expect(
      tester
          .widget<OutlinedButton>(find.byKey(const ValueKey('pump-off')))
          .onPressed,
      isNull,
    );
    expect(
      tester
          .widget<OutlinedButton>(find.byKey(const ValueKey('chiller-on')))
          .onPressed,
      isNull,
    );
    expect(
      tester
          .widget<OutlinedButton>(find.byKey(const ValueKey('chiller-off')))
          .onPressed,
      isNotNull,
    );
    expect(
      tester
          .widget<OutlinedButton>(find.byKey(const ValueKey('dehumidifier-on')))
          .onPressed,
      isNull,
    );
    expect(
      tester
          .widget<OutlinedButton>(
            find.byKey(const ValueKey('dehumidifier-off')),
          )
          .onPressed,
      isNotNull,
    );

    await tester.tap(find.byKey(const ValueKey('chiller-off')));
    await tester.pump();
    expect(firebase.lastCompressorWrite, isFalse);

    await tester.tap(find.byKey(const ValueKey('pump-on')));
    await tester.pump();
    expect(firebase.lastOutgoingPumpWrite, isTrue);

    await tester.tap(find.byKey(const ValueKey('dehumidifier-off')));
    await tester.pump();
    expect(firebase.lastDehumidifierWrite, isFalse);

    await tester.tap(find.byKey(const ValueKey('pump-auto')));
    await tester.pump();
    expect(firebase.lastModeWrite, 'auto');
  });

  testWidgets('auto mode shows PUMP, CHILLER and DEHUMIDIFIER read-only', (
    tester,
  ) async {
    final firebase = FakeRadiantFirebase(
      controlState: const ControlState(mode: 'auto'),
      monitor: const MonitorTelemetry(pumpsOn: true, mode: 'auto'),
      heartbeat: const Heartbeat(online: true, deviceId: 'RADIANT-001'),
      chillerState: const ChillerState(compressorOn: true, pump1On: false),
      dhState: const DhState(on: false),
    );
    await pumpDashboard(tester, firebase);

    expect(find.text('PUMP'), findsOneWidget);
    expect(find.text('CHILLER'), findsOneWidget);
    expect(find.text('DEHUMIDIFIER'), findsOneWidget);

    for (final id in ['pump', 'chiller', 'dehumidifier']) {
      expect(
        tester.widget<OutlinedButton>(find.byKey(ValueKey('$id-on'))).onPressed,
        isNull,
      );
      expect(
        tester
            .widget<OutlinedButton>(find.byKey(ValueKey('$id-off')))
            .onPressed,
        isNull,
      );
    }

    // Entering manual mode seeds the control node with the current plant
    // state, so an old manual command cannot start a load.
    await tester.tap(find.byKey(const ValueKey('pump-manual')));
    await tester.pump();
    expect(firebase.lastManualCompressorWrite, isTrue);
    expect(firebase.lastManualOutgoingPumpWrite, isFalse);
    expect(firebase.lastManualDehumidifierWrite, isFalse);
    expect(firebase.lastModeWrite, 'manual');
  });

  testWidgets('outdoor weather prefers the gateway weather node', (
    tester,
  ) async {
    final firebase = FakeRadiantFirebase(
      weatherNow: const WeatherNow(
        tempC: 33.5,
        dewPointC: 25.1,
        humidityPct: 61,
        feelsLikeC: 40.2,
        condition: 'Light rain',
      ),
      // Stale monitor telemetry that must not win over the weather node.
      monitor: const MonitorTelemetry(
        outdoorTempC: 31.2,
        outdoorDewPointC: 24.5,
        outdoorHumidityPct: 66,
      ),
      heartbeat: const Heartbeat(online: true, deviceId: 'RADIANT-001'),
      chillerState: const ChillerState(),
    );
    await pumpDashboard(tester, firebase);

    expect(find.text('33.5 °C'), findsOneWidget);
    expect(find.text('25.1 °C'), findsOneWidget);
    expect(find.text('61 %'), findsOneWidget);
    expect(find.textContaining('Light rain'), findsOneWidget);
  });

  testWidgets('outdoor weather falls back to monitor telemetry', (
    tester,
  ) async {
    final firebase = FakeRadiantFirebase(
      monitor: const MonitorTelemetry(
        outdoorTempC: 31.2,
        outdoorDewPointC: 24.5,
        outdoorHumidityPct: 66,
      ),
      heartbeat: const Heartbeat(online: true, deviceId: 'RADIANT-001'),
      chillerState: const ChillerState(),
    );
    await pumpDashboard(tester, firebase);

    expect(find.text('31.2 °C'), findsOneWidget);
    expect(find.text('24.5 °C'), findsOneWidget);
    expect(find.text('66 %'), findsOneWidget);
  });
}
