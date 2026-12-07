// Teste de tela do Harbour no SODOS: cores, caixa, @ SAY/GET, Inkey
PROCEDURE Main()

   LOCAL cNome := Space( 20 ), nIdade := 0, nKey, GetList := {}

   SetColor( "W+/B" )
   CLS
   @ 1, 2 SAY "Harbour " + Version() COLOR "GR+/B"
   @ 2, 2 SAY "Terminal: " + hb_gtVersion() + "  " + hb_ntos( MaxRow() + 1 ) + "x" + hb_ntos( MaxCol() + 1 )
   @ 4, 2, 9, 50 BOX "+-+|+-+| " COLOR "W+/R"
   @ 5, 4 SAY "Nome.:" COLOR "W+/R" GET cNome
   @ 6, 4 SAY "Idade:" COLOR "W+/R" GET nIdade PICTURE "999"
   READ
   @ 11, 2 SAY "Nome=" + AllTrim( cNome ) + "  Idade=" + hb_ntos( nIdade )
   @ 13, 2 SAY "Tecle algo (Esc sai)..."
   DO WHILE ( nKey := Inkey( 0 ) ) != 27
      @ 14, 2 SAY "Tecla: " + Str( nKey, 6 ) + "  "
   ENDDO
   SetColor( "W/N" )
   CLS

   RETURN
