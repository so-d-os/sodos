// animacao.dart - app de medida do F5 (GL pela placa x software): uma grade
// de quadrados girando com degrade, sombra e cantos redondos, sem parar. O
// FLUTTER.LOG mostra a cada 5 s os quadros por segundo e o custo da copia.
//
//   D:\FLUTTER\FLUTC.BAT animacao.dart ANIM
//   D:\FLUTTER\BIN\FLUTTER.EXE ANIM          (placa, se houver)
//   D:\FLUTTER\BIN\FLUTTER.EXE /SW ANIM      (software, para comparar)
import 'dart:math' as math;
import 'dart:ui' show FrameTiming;

import 'package:flutter/material.dart';

void main() {
  print('animacao: main() no SODOS');
  runApp(const MaterialApp(debugShowCheckedModeBanner: false, home: Grade()));
}

class Grade extends StatefulWidget {
  const Grade({super.key});

  @override
  State<Grade> createState() => _GradeState();
}

class _GradeState extends State<Grade> with SingleTickerProviderStateMixin {
  late final AnimationController _c =
      AnimationController(vsync: this, duration: const Duration(seconds: 4))..repeat();
  int _quadros = 0;
  DateTime _t0 = DateTime.now();
  double _fps = 0;

  // FrameTiming do engine: a cada ~60 quadros, a media do build (thread de
  // UI) e do raster no FLUTTER.LOG.
  final _tempos = <FrameTiming>[];

  void _mede(List<FrameTiming> ts) {
    _tempos.addAll(ts);
    if (_tempos.length < 60) return;
    double ms(Duration d) => d.inMicroseconds / 1000.0;
    final n = _tempos.length;
    final build = _tempos.map((t) => ms(t.buildDuration)).reduce((a, b) => a + b) / n;
    final raster = _tempos.map((t) => ms(t.rasterDuration)).reduce((a, b) => a + b) / n;
    final total = _tempos.map((t) => ms(t.totalSpan)).reduce((a, b) => a + b) / n;
    final rmax = _tempos.map((t) => ms(t.rasterDuration)).reduce(math.max);
    print('FrameTiming ($n): build ${build.toStringAsFixed(2)} ms, '
        'raster ${raster.toStringAsFixed(2)} ms (max ${rmax.toStringAsFixed(2)}), '
        'total ${total.toStringAsFixed(2)} ms');
    _tempos.clear();
  }

  @override
  void initState() {
    super.initState();
    WidgetsBinding.instance.addTimingsCallback(_mede);
    _c.addListener(() {
      _quadros++;
      final dt = DateTime.now().difference(_t0).inMilliseconds;
      if (dt >= 1000) {
        _fps = _quadros * 1000 / dt;
        _quadros = 0;
        _t0 = DateTime.now();
      }
    });
  }

  @override
  void dispose() {
    _c.dispose();
    super.dispose();
  }

  @override
  Widget build(BuildContext context) {
    return Scaffold(
      backgroundColor: const Color(0xFF0F172A),
      body: AnimatedBuilder(
        animation: _c,
        builder: (context, _) {
          final t = _c.value * 2 * math.pi;
          return Stack(
            children: [
              GridView.count(
                crossAxisCount: 12,
                padding: const EdgeInsets.all(12),
                mainAxisSpacing: 12,
                crossAxisSpacing: 12,
                children: List.generate(96, (i) {
                  final fase = t + i * 0.25;
                  final cor = HSVColor.fromAHSV(1, (i * 15 + _c.value * 360) % 360, 0.7, 0.95)
                      .toColor();
                  return Transform.rotate(
                    angle: fase,
                    child: Transform.scale(
                      scale: 0.75 + 0.2 * math.sin(fase * 2),
                      child: Container(
                        decoration: BoxDecoration(
                          borderRadius: BorderRadius.circular(16),
                          gradient: LinearGradient(colors: [cor, Colors.white]),
                          boxShadow: const [
                            BoxShadow(color: Colors.black54, blurRadius: 12, offset: Offset(4, 6)),
                          ],
                        ),
                        alignment: Alignment.center,
                        child: Text('$i',
                            style: const TextStyle(
                                fontSize: 20, fontWeight: FontWeight.bold, color: Colors.black87)),
                      ),
                    ),
                  );
                }),
              ),
              Positioned(
                left: 16,
                bottom: 16,
                child: Container(
                  padding: const EdgeInsets.symmetric(horizontal: 14, vertical: 8),
                  decoration: BoxDecoration(
                      color: Colors.black87, borderRadius: BorderRadius.circular(8)),
                  child: Text('${_fps.toStringAsFixed(1)} quadros/s',
                      style: const TextStyle(color: Colors.white, fontSize: 22)),
                ),
              ),
            ],
          );
        },
      ),
    );
  }
}
