# Sistema de control de Leds RGB con gestos usando sensor ToF matricial

![Sistema en funcionamiento](assets/images/FuncionamientoGif.gif)

## Pantalla ST7796S

El proyecto usa el driver ST7796S de Zephyr (SPI de 4 hilos, RGB565) a
320x480 en orientacion vertical. Se usa `SPI22`: la pantalla queda en
P2.06-P2.10 y el ToF conserva sus pines en P1.08/P1.09 y P1.11/P1.12. Asi no
se ocupan los pines P2.00-P2.05 de la flash QSPI ni se comparten senales entre
dispositivos. Conecta el modulo LCD asi:

| LCD | nRF54L15 DK |
| --- | --- |
| SCK / CLK | P2.06 |
| SDI / MOSI | P2.08 |
| SDO / MISO | Sin conectar (transferencia `write-only`) |
| CS | P2.07 |
| DC / A0 | P2.09 |
| RESET | P2.10 |
| GND | GND |
| VDD | VDDIO del DK, ajustado a 3.0 V o 3.3 V |
| LED / BL | VDDIO, segun el modulo |

La alimentacion y el pin de retroiluminacion dependen de la placa LCD; no
conectes una entrada de 5 V al nRF54L15 ni uses VBUS como alimentacion del LCD.
Verifica que estos pines esten disponibles en el conector de tu revision del
DK. El mapa muestra 64 zonas con un gradiente continuo de rojo a azul para
distancias de 0 a 50 cm; las zonas sin deteccion valida o a mas de 50 cm quedan
marcadas como invalidas. El mapa esta reflejado horizontalmente respecto a la
distribucion del sensor. A la derecha aparecen FPS, distancias
minima/promedio/maxima, objetivos y zonas validas. En la parte inferior se
muestra en grande y negrita el cuadrante reconocido; la accion desaparece al
segundo y el texto vuelve a `none`. El mapa superpone una division 3x3. La
cuadricula gris indica ausencia de objetivo; el contorno blanco marca el
cuadrante dentro del rango de referencia y el rojo la accion seleccionada.
Un objetivo fuera del rango se indica con un contorno gris. La
lectura del ToF, el reconocimiento y el renderizado de pantalla corren en tareas
separadas para que la transferencia de la LCD no detenga el muestreo. El mapa
se actualiza cada 4 tramas y tambien se redibuja al detectar una accion. La
pantalla muestra durante 1.5 s un patron rojo-azul al arrancar.
La parte inferior indica LISTO o la accion detectada, el estado LED ON/OFF, el
color seleccionado y el brillo con una barra.

![Dispositivo encendido](assets/images/Pantalla.jpeg)

## Aro WS2812B

El aro de 24 LED usa SPI21 y la salida MOSI P1.14. El control espera una mano
estable entre 200 y 300 mm (25 cm +/- 5 cm) y luego dispara una accion al
acercarla al menos 50 mm respecto a esa distancia de referencia. El
seguimiento del objetivo abarca 30-300 mm. La vision se divide en nueve zonas:
UP, DOWN, LEFT, RIGHT, CENTER y las cuatro diagonales. RIGHT/LEFT avanzan o
retroceden por la paleta rojo, verde, azul, naranja, cian, magenta y blanco;
UP/DOWN aumentan o reducen el brillo en 20 unidades, limitado a 0-255. CENTER
alterna el encendido y apagado del aro. Las diagonales se reconocen y muestran
con su direccion propia, pero no cambian los LED en esta version. Tras una
accion se espera 600 ms y se requieren cuatro tramas estables en el rango de
referencia para rearmar; tambien se rearma si la mano sale del campo por tres
tramas. El aro inicia apagado; el brillo inicial al encenderlo es 50.

![Dispositivo encendido](assets/images/Apagado.jpeg)

![Dispositivo encendido](assets/images/Encendido.jpeg)

Notas importantes:
*El modulo ToF personalizado del VL53L7CX debe estar conectado con los cables
 mas cortos posibles, en las pruebas se ha encontrado que relantiza mucho la
 comunicación I2C y puede generan errores en la lectura del sensor.
 Se recomienda no usar el adaptador de cable creado anteriormente porque resulta
 ser muy largo y en las pruebas se determino que fue lo que ocasiono algunos
 problemas de lectura y disminuyo la velocidad de la transferencia de datos.
