# Hold Left and Right together, then release them independently.
import pygame as p
p.init()
p.display.set_caption("KEYDOWN / KEYUP / Held keys")
screen = p.display.set_mode((480, 240))
clock = p.time.Clock()
font = p.font.Font(None, 8)
white = (255, 255, 255)
green = (0, 255, 0)
gray = (51, 51, 51)
black = (0, 0, 0)
title = font.render("Hold LEFT / RIGHT. Q or X closes.", False, white)
left_label = font.render("LEFT", False, white)
right_label = font.render("RIGHT", False, white)
help_label = font.render("Green = held. Release = gray.", False, white)
left = p.Rect(20, 60, 200, 60)
right = p.Rect(260, 60, 200, 60)
running = True
while running:
    clock.tick(30)
    for event in p.event.get():
        if event.type == p.QUIT:
            running = False
        elif event.type == p.KEYDOWN:
            print("KEYDOWN", event.key)
            if event.key == p.K_q or event.key == p.K_ESCAPE:
                running = False
        elif event.type == p.KEYUP:
            print("KEYUP", event.key)
    keys = p.key.get_pressed()
    screen.fill(black)
    if keys[p.K_LEFT]:
        p.draw.rect(screen, green, left)
    else:
        p.draw.rect(screen, gray, left)
    if keys[p.K_RIGHT]:
        p.draw.rect(screen, green, right)
    else:
        p.draw.rect(screen, gray, right)
    screen.blit(title, (20, 20))
    screen.blit(left_label, (24, 136))
    screen.blit(right_label, (264, 136))
    screen.blit(help_label, (20, 180))
    p.display.flip()
p.quit()
print("KEY TEST CLOSED")
