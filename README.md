# Reverberator
Repozytorium z plikami do projektu inżynierskiego pt. "Implementacja cyfrowego reverberatora w systemie wbudowanym"

Urządzenie zbudowane w ramach pracy inżynierskiej to stereofoniczny pedał efektu gitarowego z autorską platformą sprzętową. Projekt obejmuje modele 3d obudowy urządzenia, pliki KiCad ze schematami i płytkami oraz kod potrzebny do zaprogramowania urządzeń. Jednostka efektowa może być sterowana w standardowy sposób - za pomocą przycisków, potencjometrów i enkodera oraz poprzez protokół MIDI.

#Kod i programy
Podstawowy kod wygenerowano w STM32CubeMX v6.18.1. Projekty utworzone w tym programie importowano do STM32CubeIDE v2.2.0, tam je budowano i wgrywano je na mikrokontrolery programem STM32CubeProgrammer v2.23.0 przy użyciu ST-link V2.
Do projektowania płytek użyto programu KiCad 10.0.8. a do projektowania obudowy użyto aplikacji komputerowej FreeCAD 26.3.0. 

# UWAGA!
Projekt jest *prototypem* - płytki zawierają błędy wymagające poprawy. Układ cyfrowego potencjometru przy regulacji głośności wywołuje trzaski - cała sekcja wokół niego powinna zostać przeprojektowana. Ponadto przy projekcie sekcji analogowej popełniono błąd przy wyborze sekcji zasilania - skutkuje to trochę mniejszym maksymalnym sygnałem wejściowym ze względu na ograniczenia zakresów napięć wejścia i wyjścia wzmacniacza operacyjnego LM833. 

