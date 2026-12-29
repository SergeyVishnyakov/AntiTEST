"""Physics regression sheet. No screenshots, personal data or answer key in the PNG."""
from PIL import Image, ImageDraw, ImageFont
from pathlib import Path

img = Image.new("RGB", (1920, 1200), "white")
d = ImageDraw.Draw(img)
f = ImageFont.truetype("arial.ttf", 22)
def label(x,y,text):
    d.text((x,y),text,fill="#162033",font=f,spacing=7)

label(60,40,"1. У трёх вертикальных пружин одинаковая начальная длина. После подвешивания грузов их длины в равновесии равны\nА — 25 см, Б — 17 см, В — 21 см. Расположите маятники по возрастанию периода. Запишите три буквы без пробелов.")
label(60,135,"2. Одноатомный идеальный газ изохорно нагревают, затем адиабатически расширяют и изобарно сжимают до исходного состояния.\nОтношения максимального объёма к минимальному и максимального давления к минимальному равны 5,28 и 16. Найдите КПД цикла до целых процентов.")

def graph(x,y,axis,unit,values,step):
    def point(i,v):return x+i*90,y-v*35
    for v in range(-2,5):
        d.line((x,y-v*35,x+540,y-v*35),fill="#aaaab5")
        label(x-40,y-v*35-12,str(v*step))
    for i in range(7):
        d.line((x+i*90,y-140,x+i*90,y+70),fill="#aaaab5")
        label(x+i*90-5,y+76,str(i))
    d.line((x,y-155,x,y+70),fill="black",width=2)
    d.line((x,y,x+560,y),fill="black",width=2)
    label(x+567,y-10,unit)
    label(x-20,y-195,axis)
    d.line([point(i,v) for i,v in enumerate(values)],fill="#1264cf",width=4)

label(60,255,"3. Найдите перемещение тела за первые 6 секунд, в м.")
graph(130,520,"v, м/с","t, с",[2,2,2,0,-2,-2,-2],2)
label(960,255,"4. Найдите ускорение на участке от 1 до 3 секунд, в м/с².")
graph(1030,520,"v, м/с","t, с",[4,4,2,0,-2,-2,0],3)
label(60,720,"5. Найдите работу силы от x = 0 до x = 6 м, в Дж.")
graph(130,990,"F, Н","x, м",[0,2,4,4,4,2,0],5)
label(960,720,"6. Найдите скорость при t = 3 с, в м/с.")
graph(1030,990,"x, м","t, с",[0,1,2,2,2,3,4],5)
img.save(Path(__file__).with_name("physics.png"))
