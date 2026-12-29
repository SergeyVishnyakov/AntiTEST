"""Generate a synthetic desktop-sized worksheet without any user data."""
from pathlib import Path
from PIL import Image, ImageDraw, ImageFont

items = [
    "1. Цена выросла на 25%, затем снизилась на 20% и составила 840 руб. Какова начальная цена?",
    "2. Найдите сумму всех корней уравнения √(2x + 3) = x.",
    "3. Из 5 красных и 3 синих шаров наугад берут два без возвращения. Какова вероятность разных цветов? Дайте несократимую дробь.",
    "4. Тело массой 250 г движется со скоростью 72 км/ч. Найдите кинетическую энергию в Дж.",
    "5. Сколько целых решений имеет неравенство (x − 2)(x + 5) ≤ 0 при x ≠ 0?",
    "6. Чему равна производная функции f(x) = (3x − 2)⁴ в точке x = 2?",
    "7. Резисторы 6 Ом и 3 Ом соединены параллельно, к ним последовательно подключён резистор 4 Ом. Напряжение всей цепи 12 В. Найдите общий ток в А.",
    "8. Найдите наименьшее натуральное n, при котором 2ⁿ > 10⁶.",
]
if __name__ == "__main__":
    img = Image.new("RGB", (2560, 1440), "#eef1f4")
    draw = ImageDraw.Draw(img)
    draw.rectangle((380, 110, 2180, 1240), fill="white")
    font = ImageFont.truetype("arial.ttf", 18)
    for i, line in enumerate(items):
        assert draw.textlength(line, font=font) < 1690
        draw.text((430, 180 + i * 130), line, font=font, fill="#19222e")
    img.save(Path(__file__).with_name("quality.png"))
