PROCEDURE Main()
   LOCAL i
   ? "Ola do Harbour no SODOS"
   FOR i := 1 TO 3
      ? i, i * 2.5, Upper( "abc" ) + Str( i, 3 )
   NEXT
   ? Date(), Time()
   RETURN
