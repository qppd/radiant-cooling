import 'dart:math';

import 'package:flutter/material.dart';

import '../models/telemetry.dart';
import '../services/dew_point.dart';
import '../services/radiant_firebase.dart';
import '../widgets/device_status_strip.dart';
import '../widgets/section_card.dart';

class DashboardScreen extends StatefulWidget {
  const DashboardScreen({
    super.key,
    required this.firebase,
    required this.linkedId,
    this.onRefresh,
  });

  final RadiantFirebase firebase;
  final String? linkedId;
  final VoidCallback? onRefresh;

  @override
  State<DashboardScreen> createState() => _DashboardScreenState();
}

class _DashboardScreenState extends State<DashboardScreen> {
  @override
  void initState() {
    super.initState();
    // Keep the Firebase service aware of the current linked system so
    // control writes hit the right path.
    if (widget.linkedId != null) {
      widget.firebase.setLinkedId(widget.linkedId!);
    }
  }

  @override
  void didUpdateWidget(DashboardScreen old) {
    super.didUpdateWidget(old);
    if (widget.linkedId != old.linkedId && widget.linkedId != null) {
      widget.firebase.setLinkedId(widget.linkedId!);
    }
  }

  String _fmt(double? v, {int digits = 1}) =>
      v == null || v <= -90 ? '—' : '${v.toStringAsFixed(digits)} °C';

  String _pct(double? v) =>
      v == null || v <= 0 ? '—' : '${v.toStringAsFixed(0)} %';

  String _time(int? ts) {
    if (ts == null) return '—';
    final t = DateTime.fromMillisecondsSinceEpoch(ts * 1000).toLocal();
    final h = t.hour.toString().padLeft(2, '0');
    final m = t.minute.toString().padLeft(2, '0');
    return '$h:$m';
  }

  Future<void> _toggleMode(
    BuildContext context,
    bool manual,
    ChillerState? state,
    DhState? dhState,
  ) async {
    try {
      if (manual) {
        // Seed the manual outputs with the plant's live state so a stale
        // command from an earlier session cannot start a load.
        await widget.firebase.enterManualMode(
          compressorOn: state?.compressorOn ?? false,
          outgoingPumpOn: state?.pump1On ?? false,
          dehumidifierOn: dhState?.on ?? false,
        );
      } else {
        await widget.firebase.setMode('auto');
      }
    } catch (_) {
      if (!context.mounted) return;
      ScaffoldMessenger.of(
        context,
      ).showSnackBar(const SnackBar(content: Text('Could not change mode')));
    }
  }

  Future<void> _toggleCompressor(BuildContext context, bool on) async {
    try {
      await widget.firebase.setCompressor(on);
    } catch (_) {
      if (!context.mounted) return;
      ScaffoldMessenger.of(context).showSnackBar(
        const SnackBar(content: Text('Could not set chiller state')),
      );
    }
  }

  Future<void> _toggleOutgoingPump(BuildContext context, bool on) async {
    try {
      await widget.firebase.setOutgoingPump(on);
    } catch (_) {
      if (!context.mounted) return;
      ScaffoldMessenger.of(
        context,
      ).showSnackBar(const SnackBar(content: Text('Could not set pump state')));
    }
  }

  Future<void> _toggleDehumidifier(BuildContext context, bool on) async {
    try {
      await widget.firebase.setDehumidifier(on);
    } catch (_) {
      if (!context.mounted) return;
      ScaffoldMessenger.of(context).showSnackBar(
        const SnackBar(content: Text('Could not set dehumidifier state')),
      );
    }
  }

  @override
  Widget build(BuildContext context) {
    if (widget.linkedId == null) {
      return const _NotLinkedView();
    }
    return RefreshIndicator(
      onRefresh: widget.onRefresh != null
          ? () async {
              widget.onRefresh!();
              await Future<void>.delayed(const Duration(milliseconds: 500));
            }
          : () async {},
      child: ListView(
        padding: const EdgeInsets.all(16),
        children: [
          DeviceStatusStrip(firebase: widget.firebase),
          const SizedBox(height: 12),
          _StatusCard(
            stream: widget.firebase.heartbeatStream(),
            linkedId: widget.linkedId!,
            time: _time,
          ),
          const SizedBox(height: 12),
          _ControlSourceBadge(firebase: widget.firebase),
          const SizedBox(height: 12),
          SectionCard(
            title: 'Room climate',
            icon: Icons.thermostat_outlined,
            child: StreamBuilder<DhTelemetry>(
              stream: widget.firebase.dhStream(),
              builder: (context, dhSnap) {
                final dh = dhSnap.data;
                return StreamBuilder<DhState>(
                  stream: widget.firebase.dhStateStream(),
                  builder: (context, stSnap) {
                    final dehumOn = stSnap.data?.on ?? false;
                    return Column(
                      crossAxisAlignment: CrossAxisAlignment.start,
                      children: [
                        _MetricRow(
                          children: [
                            _Metric(
                              label: 'Temperature',
                              value: _fmt(dh?.tempC),
                              highlighted: true,
                            ),
                            _Metric(
                              label: 'Humidity',
                              value: _pct(dh?.humidityPct),
                              highlighted: true,
                            ),
                          ],
                        ),
                        const SizedBox(height: 12),
                        _StatusTile(label: 'Dehumidifier', on: dehumOn),
                      ],
                    );
                  },
                );
              },
            ),
          ),
          const SizedBox(height: 12),
          SectionCard(
            title: 'Outdoor weather',
            icon: Icons.wb_sunny_outlined,
            // The gateway publishes its WeatherAPI reading to its own node;
            // fall back to the outdoor_* fields inside monitor telemetry for
            // a gateway that has not been reflashed yet.
            child: StreamBuilder<WeatherNow>(
              stream: widget.firebase.weatherStream(),
              builder: (context, wSnap) {
                final wx = wSnap.data;
                return StreamBuilder<MonitorTelemetry>(
                  stream: widget.firebase.monitorStream(),
                  builder: (context, snap) {
                    final t = snap.data;
                    final tempC = wx?.tempC ?? t?.outdoorTempC;
                    final dewC = wx?.dewPointC ?? t?.outdoorDewPointC;
                    final humidity = wx?.humidityPct ?? t?.outdoorHumidityPct;
                    final condition = wx?.condition;
                    return Column(
                      crossAxisAlignment: CrossAxisAlignment.start,
                      children: [
                        _MetricRow(
                          children: [
                            _Metric(label: 'Temp', value: _fmt(tempC)),
                            _Metric(label: 'Dew point', value: _fmt(dewC)),
                            _Metric(label: 'Humidity', value: _pct(humidity)),
                          ],
                        ),
                        if (condition != null && condition.isNotEmpty) ...[
                          const SizedBox(height: 8),
                          Text(
                            '$condition · feels like '
                            '${_fmt(wx?.feelsLikeC)}',
                            style: Theme.of(context).textTheme.bodySmall
                                ?.copyWith(
                                  color: Theme.of(context).colorScheme.outline,
                                ),
                          ),
                        ],
                      ],
                    );
                  },
                );
              },
            ),
          ),
          const SizedBox(height: 12),
          SectionCard(
            title: 'Tank temps (WaterChiller)',
            icon: Icons.water_drop_outlined,
            child: StreamBuilder<ChillerTelemetry>(
              stream: widget.firebase.chillerStream(),
              builder: (context, csnap) {
                final ch = csnap.data;
                return _MetricRow(
                  children: [
                    _Metric(label: 'Outlet', value: _fmt(ch?.outgoingTempC)),
                    _Metric(label: 'Inlet', value: _fmt(ch?.ingoingTempC)),
                    _Metric(label: 'Coldest', value: _fmt(ch?.waterTempC)),
                  ],
                );
              },
            ),
          ),
          const SizedBox(height: 12),
          SectionCard(
            title: 'Pipe sensors (Ceiling DS18B20)',
            icon: Icons.sensors,
            child: StreamBuilder<MonitorTelemetry>(
              stream: widget.firebase.monitorStream(),
              builder: (context, snap) {
                final t = snap.data;
                final temps = t?.tempsC ?? const <double?>[];
                if (temps.isEmpty) {
                  return Text(
                    'No pipe readings yet',
                    style: Theme.of(context).textTheme.bodySmall,
                  );
                }
                const labels = ['Pipe 1', 'Pipe 2', 'Pipe 3', 'Pipe 4'];
                return _MetricRow(
                  children: [
                    for (var i = 0; i < temps.length && i < labels.length; i++)
                      _Metric(label: labels[i], value: _fmt(temps[i])),
                    _Metric(label: 'Delta T', value: _fmt(t?.deltaTC)),
                  ],
                );
              },
            ),
          ),
          const SizedBox(height: 12),
          // ── Control section (pump + chiller, auto/manual) ─────────────
          SectionCard(
            title: 'Control',
            icon: Icons.power_settings_new,
            // Streamed straight off the control node the app writes, so a
            // toggle is reflected immediately instead of after the next 5 s
            // telemetry cycle. Monitor telemetry stays the source for what
            // the gateway decided on its own.
            child: StreamBuilder<ControlState>(
              stream: widget.firebase.controlStream(widget.linkedId!),
              builder: (context, ctrlSnap) {
                final ctrl = ctrlSnap.data;
                return StreamBuilder<MonitorTelemetry>(
                  stream: widget.firebase.monitorStream(),
                  builder: (context, monSnap) {
                    final mode = ctrl?.mode ?? monSnap.data?.mode ?? 'auto';
                    final manual = mode == 'manual';
                    return StreamBuilder<ChillerState>(
                      stream: widget.firebase.chillerStateStream(),
                      builder: (context, chSnap) {
                        final state = chSnap.data;
                        return StreamBuilder<DhState>(
                          stream: widget.firebase.dhStateStream(),
                          builder: (context, dhSnap) {
                            final dh = dhSnap.data;
                            // In manual mode the control node is the freshest
                            // source (the app just wrote it); in auto mode the
                            // device's reported state wins.
                            final pumpOn = manual
                                ? (ctrl?.outgoingPumpOn ??
                                      state?.pump1On ??
                                      false)
                                : (state?.pump1On ??
                                      ctrl?.outgoingPumpOn ??
                                      false);
                            final chillerOn = manual
                                ? (ctrl?.compressorOn ??
                                      state?.compressorOn ??
                                      false)
                                : (state?.compressorOn ??
                                      ctrl?.compressorOn ??
                                      false);
                            final dehumidifierOn = manual
                                ? (ctrl?.dehumidifierOn ?? dh?.on ?? false)
                                : (dh?.on ?? ctrl?.dehumidifierOn ?? false);
                            return Column(
                              crossAxisAlignment: CrossAxisAlignment.start,
                              children: [
                                _DeviceControl(
                                  id: 'pump',
                                  label: 'PUMP',
                                  on: pumpOn,
                                  manual: manual,
                                  onModeChanged: (wantManual) => _toggleMode(
                                    context,
                                    wantManual,
                                    state,
                                    dh,
                                  ),
                                  onSetOn: (on) =>
                                      _toggleOutgoingPump(context, on),
                                ),
                                const Divider(height: 24),
                                _DeviceControl(
                                  id: 'chiller',
                                  label: 'CHILLER',
                                  on: chillerOn,
                                  manual: manual,
                                  onModeChanged: (wantManual) => _toggleMode(
                                    context,
                                    wantManual,
                                    state,
                                    dh,
                                  ),
                                  onSetOn: (on) =>
                                      _toggleCompressor(context, on),
                                ),
                                const Divider(height: 24),
                                _DeviceControl(
                                  id: 'dehumidifier',
                                  label: 'DEHUMIDIFIER',
                                  on: dehumidifierOn,
                                  manual: manual,
                                  onModeChanged: (wantManual) => _toggleMode(
                                    context,
                                    wantManual,
                                    state,
                                    dh,
                                  ),
                                  onSetOn: (on) =>
                                      _toggleDehumidifier(context, on),
                                ),
                              ],
                            );
                          },
                        );
                      },
                    );
                  },
                );
              },
            ),
          ),
          const SizedBox(height: 12),
          SectionCard(
            title: 'Dew point (computed live)',
            icon: Icons.shield_outlined,
            child: StreamBuilder<MonitorTelemetry>(
              stream: widget.firebase.monitorStream(),
              builder: (context, snap) {
                final t = snap.data;
                return StreamBuilder<DhTelemetry>(
                  stream: widget.firebase.dhStream(),
                  builder: (context, dhSnap) {
                    final dh = dhSnap.data;
                    return StreamBuilder<ControlParams>(
                      stream: widget.firebase.controlParamsStream(),
                      builder: (context, cSnap) {
                        final outdoor = dewPointC(
                          t?.outdoorTempC,
                          t?.outdoorHumidityPct,
                        );
                        final indoor = dewPointC(dh?.tempC, dh?.humidityPct);
                        final ref = _higher(outdoor, indoor);
                        final params = cSnap.data ?? const ControlParams();
                        final floor = ref == null
                            ? null
                            : ref + params.dewpointMarginC;
                        final margin = params.dewpointMarginC;
                        return Column(
                          crossAxisAlignment: CrossAxisAlignment.start,
                          children: [
                            _MetricRow(
                              children: [
                                _Metric(
                                  label: 'Outdoor DP',
                                  value: _fmt(outdoor),
                                ),
                                _Metric(
                                  label: 'Indoor DP',
                                  value: _fmt(indoor),
                                ),
                                _Metric(
                                  label: 'Ref DP',
                                  value: _fmt(ref),
                                  highlighted: true,
                                ),
                                _Metric(
                                  label: 'Water floor',
                                  value: _fmt(floor),
                                  highlighted: true,
                                ),
                              ],
                            ),
                            const SizedBox(height: 8),
                            Text(
                              'Ref DP = max(outdoor, indoor) · floor = '
                              'ref + margin ($margin °C) — computed from '
                              'the live Firebase stream.',
                              style: Theme.of(context).textTheme.bodySmall
                                  ?.copyWith(
                                    color: Theme.of(
                                      context,
                                    ).colorScheme.outline,
                                  ),
                            ),
                          ],
                        );
                      },
                    );
                  },
                );
              },
            ),
          ),
          const SizedBox(height: 12),
          SectionCard(
            title: 'Condensation safety (gateway)',
            icon: Icons.verified_outlined,
            child: StreamBuilder<MonitorTelemetry>(
              stream: widget.firebase.monitorStream(),
              builder: (context, snap) {
                final t = snap.data;
                return _MetricRow(
                  children: [
                    _Metric(label: 'Ref dew point', value: _fmt(t?.dewPointC)),
                    _Metric(
                      label: 'Water floor',
                      value: _fmt(t?.waterFloorC),
                      highlighted: true,
                    ),
                  ],
                );
              },
            ),
          ),
          const SizedBox(height: 12),
          StreamBuilder<Heartbeat>(
            stream: widget.firebase.heartbeatStream(),
            builder: (context, snap) {
              return Center(
                child: Text(
                  'Last update: ${_time(snap.data?.ts)} · '
                  'device ${snap.data?.deviceId ?? widget.linkedId}',
                  style: Theme.of(context).textTheme.bodySmall,
                ),
              );
            },
          ),
        ],
      ),
    );
  }
}

class _NotLinkedView extends StatelessWidget {
  const _NotLinkedView();

  @override
  Widget build(BuildContext context) {
    return Center(
      child: Column(
        mainAxisSize: MainAxisSize.min,
        children: [
          Icon(
            Icons.link_off,
            size: 56,
            color: Theme.of(context).colorScheme.outline,
          ),
          const SizedBox(height: 12),
          const Text('No system linked yet'),
          const SizedBox(height: 4),
          Text(
            'Go to Settings and enter the SYSTEM_ID of your gateway.',
            style: Theme.of(context).textTheme.bodySmall,
          ),
        ],
      ),
    );
  }
}

double? _higher(double? a, double? b) {
  if (a == null && b == null) return null;
  if (a == null) return b;
  if (b == null) return a;
  return max(a, b);
}

class _StatusCard extends StatelessWidget {
  const _StatusCard({
    required this.stream,
    required this.linkedId,
    required this.time,
  });

  final Stream<Heartbeat> stream;
  final String linkedId;
  final String Function(int?) time;

  @override
  Widget build(BuildContext context) {
    return StreamBuilder<Heartbeat>(
      stream: stream,
      builder: (context, snap) {
        final hb = snap.data;
        final online = hb?.online ?? false;
        return Card(
          color: online
              ? Theme.of(context).colorScheme.primaryContainer
              : Theme.of(context).colorScheme.surfaceContainerHighest,
          child: ListTile(
            leading: Icon(
              online ? Icons.check_circle : Icons.error_outline,
              color: online
                  ? Colors.green.shade700
                  : Theme.of(context).colorScheme.error,
            ),
            title: Text(online ? 'Gateway online' : 'Gateway offline'),
            subtitle: Text('System $linkedId · heartbeat ${time(hb?.ts)}'),
            trailing: const Icon(Icons.router),
          ),
        );
      },
    );
  }
}

class _MetricRow extends StatelessWidget {
  const _MetricRow({required this.children});

  final List<Widget> children;

  @override
  Widget build(BuildContext context) {
    return Wrap(spacing: 24, runSpacing: 12, children: children);
  }
}

class _Metric extends StatelessWidget {
  const _Metric({
    required this.label,
    required this.value,
    this.highlighted = false,
  });

  final String label;
  final String value;
  final bool highlighted;

  @override
  Widget build(BuildContext context) {
    final theme = Theme.of(context);
    return Column(
      crossAxisAlignment: CrossAxisAlignment.start,
      children: [
        Text(label, style: theme.textTheme.bodySmall),
        Text(
          value,
          style: theme.textTheme.titleLarge?.copyWith(
            color: highlighted ? theme.colorScheme.primary : null,
            fontWeight: highlighted ? FontWeight.bold : null,
          ),
        ),
      ],
    );
  }
}

/// One controllable output on the Control card: live state, an auto/manual
/// selector and manual ON/OFF buttons.
class _DeviceControl extends StatelessWidget {
  const _DeviceControl({
    required this.id,
    required this.label,
    required this.on,
    required this.manual,
    required this.onModeChanged,
    required this.onSetOn,
  });

  /// Used to build stable keys for widget tests and tooling.
  final String id;
  final String label;
  final bool on;
  final bool manual;
  final ValueChanged<bool> onModeChanged;
  final ValueChanged<bool> onSetOn;

  @override
  Widget build(BuildContext context) {
    final theme = Theme.of(context);
    final onColor = Colors.green.shade700;
    final offColor = theme.colorScheme.outline;
    return Column(
      crossAxisAlignment: CrossAxisAlignment.start,
      children: [
        Row(
          children: [
            Text(
              label,
              style: theme.textTheme.titleMedium?.copyWith(
                fontWeight: FontWeight.w600,
              ),
            ),
            const Spacer(),
            Icon(
              on ? Icons.power : Icons.power_off,
              size: 18,
              color: on ? onColor : offColor,
            ),
            const SizedBox(width: 6),
            Text(
              on ? 'ON' : 'OFF',
              key: ValueKey('$id-state'),
              style: theme.textTheme.labelLarge?.copyWith(
                color: on ? onColor : offColor,
                fontWeight: FontWeight.bold,
              ),
            ),
          ],
        ),
        const SizedBox(height: 8),
        Wrap(
          spacing: 8,
          runSpacing: 8,
          crossAxisAlignment: WrapCrossAlignment.center,
          children: [
            ChoiceChip(
              key: ValueKey('$id-auto'),
              label: const Text('AUTO'),
              selected: !manual,
              onSelected: (selected) {
                if (selected) onModeChanged(false);
              },
            ),
            ChoiceChip(
              key: ValueKey('$id-manual'),
              label: const Text('MANUAL'),
              selected: manual,
              onSelected: (selected) {
                if (selected) onModeChanged(true);
              },
            ),
            OutlinedButton(
              key: ValueKey('$id-on'),
              onPressed: manual && !on ? () => onSetOn(true) : null,
              child: const Text('ON'),
            ),
            OutlinedButton(
              key: ValueKey('$id-off'),
              onPressed: manual && on ? () => onSetOn(false) : null,
              child: const Text('OFF'),
            ),
          ],
        ),
      ],
    );
  }
}

class _StatusTile extends StatelessWidget {
  const _StatusTile({required this.label, required this.on});

  final String label;
  final bool on;

  @override
  Widget build(BuildContext context) {
    return Row(
      children: [
        Icon(
          on ? Icons.power : Icons.power_off,
          size: 18,
          color: on
              ? Colors.green.shade700
              : Theme.of(context).colorScheme.outline,
        ),
        const SizedBox(width: 8),
        Text(label),
        const Spacer(),
        Text(
          on ? 'ON' : 'OFF',
          style: Theme.of(context).textTheme.labelLarge?.copyWith(
            color: on
                ? Colors.green.shade700
                : Theme.of(context).colorScheme.outline,
            fontWeight: FontWeight.bold,
          ),
        ),
      ],
    );
  }
}

class _ControlSourceBadge extends StatelessWidget {
  const _ControlSourceBadge({required this.firebase});

  final RadiantFirebase firebase;

  @override
  Widget build(BuildContext context) {
    return StreamBuilder<MonitorTelemetry>(
      stream: firebase.monitorStream(),
      builder: (context, snap) {
        final source = snap.data?.controlSource;
        String label;
        IconData icon;
        Color color;
        switch (source) {
          case 'weather+sensors':
            label = 'Weather + Sensors';
            icon = Icons.cloud_outlined;
            color = Colors.green.shade700;
            break;
          case 'sensors_only':
            label = 'Sensors Only';
            icon = Icons.wifi_off;
            color = Colors.orange.shade700;
            break;
          case 'failsafe':
            label = 'Failsafe';
            icon = Icons.warning_amber_rounded;
            color = Colors.red.shade700;
            break;
          default:
            // No telemetry yet or unknown source — show nothing
            return const SizedBox.shrink();
        }
        return Container(
          padding: const EdgeInsets.symmetric(horizontal: 12, vertical: 8),
          decoration: BoxDecoration(
            color: color.withValues(alpha: 0.1),
            borderRadius: BorderRadius.circular(8),
            border: Border.all(color: color.withValues(alpha: 0.4)),
          ),
          child: Row(
            mainAxisSize: MainAxisSize.min,
            children: [
              Icon(icon, size: 18, color: color),
              const SizedBox(width: 8),
              Text(
                label,
                style: Theme.of(context).textTheme.labelLarge?.copyWith(
                  color: color,
                  fontWeight: FontWeight.w600,
                ),
              ),
            ],
          ),
        );
      },
    );
  }
}
