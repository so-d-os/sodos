PROCEDURE Main()
   LOCAL n
   CLS
   ? "Teclas (Esc sai):"
   DO WHILE ( n := Inkey( 0 ) ) != 27
      ?? n
   ENDDO
   RETURN
