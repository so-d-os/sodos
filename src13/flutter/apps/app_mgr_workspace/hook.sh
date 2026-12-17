#!/bin/bash
# Remendo do app_mgr_workspace (o mesmo do app_clinica: o package_core e comum) para o SODOS (roda na pasta de trabalho do app):
# o sign_in_page_with_google.dart importa dart:html, que so existe na web.
# Import condicional: na web o dart:html, fora dela um substituto que abre a
# pagina pelo url_launcher.
F=../package_core/lib/modules/institutional/presenter/sign_in/sign_in_page_with_google.dart
[ -f "$F" ] || exit 0
# o app ja nao importa o dart:html direto (passou ao universal_html, que roda
# fora da web): nada a remendar
grep -q "^import 'dart:html' as html;" "$F" || { echo "hook: $(basename "$F") sem dart:html, nada a remendar"; exit 0; }
sed -i "s|^import 'dart:html' as html;|import 'html_fora_da_web.dart' if (dart.library.html) 'dart:html' as html;|" "$F"
cat > "$(dirname "$F")/html_fora_da_web.dart" <<'EOF'
// Substituto do dart:html fora da web (SODOS, desktop): o que o
// sign_in_page_with_google.dart usa. O login pelo Google na janela do
// navegador nao volta para o app (nao ha postMessage).
import 'package:url_launcher/url_launcher.dart';

class MensagemFalsa {
  dynamic get data => null;
}

class JanelaFalsa {
  Stream<MensagemFalsa> get onMessage => const Stream<MensagemFalsa>.empty();
  void open(String url, String alvo) {
    launchUrl(Uri.parse(url));
  }
}

final JanelaFalsa window = JanelaFalsa();
EOF
grep -n "html_fora_da_web" "$F"
