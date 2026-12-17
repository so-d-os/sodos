// App de teste do F4: so formas e cores (sem fonte), para conferir o primeiro
// quadro do renderizador por software no FLUTMIN.EXE. Fundo azul, quadrado
// laranja de 200x200 no centro e uma faixa verde de 40 px no alto.
import 'package:flutter/widgets.dart';

void main() {
  print('ola_sodos: main() no SODOS');
  runApp(const Ola());
}

class Ola extends StatelessWidget {
  const Ola({super.key});

  @override
  Widget build(BuildContext context) {
    // Sem WidgetsApp/MaterialApp ninguem poe a Directionality, e o Stack
    // precisa dela para alinhar os filhos.
    return const Directionality(
      textDirection: TextDirection.ltr,
      child: ColoredBox(
      color: Color(0xFF1E40AF),
      child: Stack(
        children: [
          Positioned(
            left: 0,
            top: 0,
            right: 0,
            height: 40,
            child: ColoredBox(color: Color(0xFF16A34A)),
          ),
          Center(
            child: SizedBox(
              width: 200,
              height: 200,
              child: ColoredBox(color: Color(0xFFF97316)),
            ),
          ),
        ],
      ),
      ),
    );
  }
}
